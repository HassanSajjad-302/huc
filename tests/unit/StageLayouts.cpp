#include "support/Staging.h"
#include <algorithm>

namespace {
using namespace huc;
using namespace test::staging;

TEST(stage_selected_types) {
    auto output = success(expand(R"(
struct Ptr<T:auto>{let p:T*;fn init(&mut self):p=null{}}
struct Link<N:i32>{let mut next:Ptr<Link<N+1>>;fn init(&mut self){}}
fn main()->i32{let l:Link<0> = Link<0>();return l.next.p==null?0:1;}
)"));
    auto forward = output.find("struct __huc_Link_");
    auto ptr = output.find("struct __huc_Ptr_");
    auto link = output.find("struct __huc_Link_", forward + 1);
    CHECK(forward < ptr && ptr < link && link != std::string::npos);
    CHECK(output.find(";", forward) < output.find("{", forward));
    CHECK(output.find("struct __huc_Link_", link + 1) == std::string::npos);
    success(expand(R"(
struct Hold<T:auto>{@meta::error("only a name was requested");}
type Alias=Hold<u8>;
fn decl(p:Alias*)->Hold<i32>*{return null;}
fn ignore<T:auto>()->i32{return 1;}
fn test()->i32{return ignore<Hold<i16>>();}
)"));
    run(R"(
struct Arena<T:auto>;
struct Node{let p:Arena<Node>*;}
struct Arena<U:auto>{let n:i32;}
let stride:usize=size_of<Arena<Node>*>();
impl Arena<V:auto>{fn count(&self)->i32{return self.n;}}
fn main()->i32{let a:Arena<Node> = Arena<Node>(42);let n:Node=Node(&a);return n.p->count()-42;}
)");
    error(R"(
struct Arena<T:auto>{let n:i32;}
let stride:usize=size_of<Arena<i32>>();
impl Arena<V:auto>{fn count(&self)->i32{return self.n;}}
)",
          D::err_late_impl);
}

TEST(stage_alias_type_arguments) {
    run(R"(
struct Box<T:auto>{let v:T;}
type Small=Box<u8>;
type Ref=Small*;
type Again=Small;
fn value(p:Box<Box<u8>>*)->i32{return as<i32>(p->v.v);}
fn bytes<T:auto>()->usize{return size_of<T>();}
fn main()->i32{
    let outer:Box<Small> = Box<Again>(Small(42));
    return bytes<Ref>()==bytes<Box<u8>*>() ? value(&outer)-42 : 1;
}
)");
    run(R"(
type Byte=u8;
type Ref=mut Byte*;
fn1 number(x:Byte){return meta::local{let mut n:Byte=$x;};}
fn bump(p:Ref)->void{if1(meta::is_writable(p)){*p+=1;}}
fn main()->i32{#number(41);bump(&n);return as<i32>(n)-42;}
)");
}

TEST(stage_waiting_for_layout) {
    const std::string types = R"(
import std;
struct File {let mut fd:i32;fn init(&mut self):fd=1{}fn drop(&mut self)->void{}}
struct Entry<K:auto,V:auto>{let key:K;let mut value:V;}
struct Json{
    let mut members:std::Vector<Entry<std::String,Json>>;
)";
    auto text = success(expand(types + R"(
    fn init(&mut self){}
    fn key(&self)->std::String*{return &self.members.slots[0].key;}
}
fn main()->i32{
    let mut j:Json;
    j.members.push(Entry<std::String,Json>(std::String("hello"),Json()));
    let k:Json=copy j;
    return as<i32>(k.key()->size())-5;
}
)"));
    auto forward = text.find("struct __huc_Entry_");
    auto json = text.find("struct Json {");
    auto body = text.find("struct __huc_Entry_", forward + 1);
    auto impl = text.find("impl Json");
    CHECK(forward < json && json < body && body < impl && impl != std::string::npos);
    test::Program app(OptimizationLevel::O0);
    app.source(text);
    app.compile();
    CHECK(app.run().empty());
    auto failure = expand(types + "let mut file:File;fn init(&mut self){}}");
    CHECK(!failure.succeeded() && failure.diagnostics().back().id == D::err_early_answer);
    auto &notes = failure.diagnostics().back().notes;
    for (auto field : {"value", "file"}) {
        CHECK(std::any_of(notes.begin(), notes.end(), [&](auto &n) {
            return n.id == D::note_dependency && failure.sources().text(n.span) == field;
        }));
    }
    run(R"(
import std;
struct File{let mut fd:i32;fn init(&mut self):fd=1{}fn drop(&mut self)->void{}}
struct Tree<T:auto>{
    let item:T;
    let mut children:std::Vector<Tree<T>>;
    fn init(&mut self,mut item:T):item=item{}
}
fn main()->i32{
    let mut trees:std::Vector<Tree<File>>;
    trees.push(Tree<File>(File()));
    return trees.view().get(0)->item.fd-1;
}
)");
}

TEST(stage_waiting_arrays) {
    run(R"(
import std;
struct Entry<T:auto>{let mut values:T[2][2];}
struct Json{
    let mut items:std::Vector<Entry<Json>>;
    let mut n:i32;
    fn init(&mut self):n=21{}
}
fn inspect<>()->i32{
    let mut j:Json;
    let mut e:Entry<Json>;
    j.items.push(e);
    let k:Json=copy j;
    return k.n+k.items.view().get(0)->values[1][1].n;
}
fn main()->i32{return @inspect<>()+inspect<>()-84;}
)");
    // Only destruction needs the C standard library in this program.
    run(R"(
import std;
struct Entry<T:auto>{let mut items:T[2];}
struct [nocopy] Node {let mut entries:std::Vector<Entry<Node>>;}
fn main()->i32{return is_copyable<Entry<Node>>()?1:0;}
)");
}
TEST(stage_family_binders) {
    run(R"(
struct Box<T:auto>{let value:T;}
struct Other<T:auto>{let value:T;}
struct Tuple<Types:meta::Args>{let n:i32;}
fn arity<X:auto>()->usize{return 0;}
fn arity<C:auto,Types:meta::Args><C<Types>>()->usize{return Types.size();}
fn width<X:auto>()->i32{return 0;}
fn width<C:auto,T:auto><C<T>>()->i32{
    let v:C<u8> = C<u8>(1);
    return as<i32>(size_of<T>())+as<i32>(v.value);
}
fn width<T:auto><Box<T>>()->i32{return 35;}
fn main()->i32{
    return width<Box<i32>>()+width<Other<u32>>()+as<i32>(@arity<Tuple<i32,u8>>())-42;
}
)");
    run(R"(
struct Cell<T:auto>{let value:T;}
struct Cell<T:auto><T*>{let value:T*;}
impl Cell<S:auto>{fn get(&self)->S{return self.value;}}
impl Cell<S:auto><S*>{fn get(&self)->S{return *self.value;}}
fn main()->i32{
    let a:Cell<i32> = Cell<i32>(21);
    let b:Cell<i32*> = Cell<i32*>(&a.value);
    return a.get()+b.get()-42;
}
)");
}

TEST(stage_named_auto) {
    run(R"(
struct Box<T:auto>{let value:T;}
let global:Box<auto> = Box<i32>(10);
let1 selected:Box<auto> = Box<i32>(11);
fn main()->i32{
    let box:Box<Box<auto>> = Box<Box<i32>>(Box<i32>(21));
    return global.value+@(selected.value)+box.value.value-42;
}
)");
    run(R"(
import std;
fn main()->i32{
    let mut v:std::Vector<i32>;
    v.push(42);
    let w:std::Vector<auto> = v;
    return *w.view().get(0)-42;
}
)");
    error("struct Box<T:auto>{let n:T;}fn f()->void{let b:Box<auto> = 42;}", D::err_auto_match);
}

TEST(stage_forward_binding) {
    run(R"(
fn sum<Types:meta::Args>(args:Types)->i32;
fn n<N:i32=2>()->i32;
fn pick<T:auto>(p:mut? T*)->mut<p> T*;
fn main()->i32{let x:i32=40;return sum(*pick(&x),n<>())-42;}
fn sum<Entries:meta::Args>(values:Entries)->i32{return values[0]+values[1];}
fn [inline] n<M:i32>()->i32{return M;}
fn pick<U:auto>(q:mut? U*)->mut<q> U*{return q;}
)");
    error("fn f<N:i32>()->i32; fn f<N:i32=3>()->i32{return N;}", D::err_family_forward);
    error("fn f<T:auto>(x:i32)->T; fn f<T:auto>(x:u32)->T{return x;}", D::err_family_forward);
    error("struct S{fn data<>(&mut? self)->i32{return 1;} fn data(&self)->i32{return 2;}}",
          D::err_family_name);
    run(R"(
struct Link {let next:Link*;let n:i32;}
let head<N:i32>{let head:Link=Link(&head,N);}
fn main()->i32{return head<42>.next->n-42;}
)");
}

TEST(stage_generated_overloads) {
    run(R"(
fn measure<T:auto>(value:T)->i32{
    #meta::module_before{fn width(x:$T)->i32{return as<i32>(size_of<$T>());}}
    return width(value);
}
fn main()->i32{return measure(1i32)+measure(1u64)-12;}
)");
}
TEST(stage_query_only) {
    auto text = success(expand(R"(
fn f<N:i32>()->i32{@meta::error("this request needs only the signature");return N;}
fn report<>(n:usize)->usize{return n;}
fn main()->i32{let x:i32=5;return as<i32>(size_of<type_of(f<1>())>()-@report(size_of<type_of(x)>()));}
)"));
    CHECK(text.find("__huc_f_") == std::string::npos);
    run(R"(
struct Inner{let mut n:i32;}
struct [pack(1)] Record{let tag:u8=0;let mut inner:Inner;}
let data:Record=Record(Inner(42));
fn main()->i32{return is_default_initializable<Record>()?1:data.inner.n-42;}
)");
    run(R"(
import std;
fn count()->usize{return 3;}
union U{let mut children:std::Vector<U>;let mut n:i32[count()];}
fn main()->i32{let mut u:U;u.n[2]=42;return u.n[2]-42;}
)");
}
} // namespace

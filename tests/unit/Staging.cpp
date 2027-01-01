#include "support/Staging.h"
#include <algorithm>

namespace {
using namespace huc;
using namespace test::staging;
TEST(stage_program_and_compiler) {
    auto s = expand(R"(
fn value()->i32{
    if1(meta::for_program()){return 3;}else{return 7;}
}
fn other<>()->i32{
    if1(meta::for_program()){return 5;}else{return 8;}
}
fn unused<T:auto>() -> T { this is deliberately not parsed ! }
fn main()->i32 {
    let a:i32=@value();
    let b:i32=@other();
    return a==7 && b==8 && value()==3 && other()==5?0:1;
})");
    auto result = success(s);
    CHECK(result.find("let a: i32 = 7;") != std::string::npos);
    CHECK(result.find("let b: i32 = 8;") != std::string::npos);
    CHECK(result.find("return 5;") != std::string::npos);
    CHECK(result.find("unused") == std::string::npos);
}
TEST(stage_distinct_scopes) {
    auto s = expand(R"(
let1 size: i32=91;
let1 i:i32=42;
let1 n:i32=77;
let1 done: i32=34;
let1 Red: i32=56;
let1 Count: i32=88;
enum Color:u8 { Red, Blue }
struct Item {
    let n:i32;
    fn init(&mut self,size:i32): n=size {}
    fn size(&self)->i32{return self.n;}
}
fn main()->i32 {
    let x:Item=Item(1);
    if(x.size()!=1){return 1;}
    for(let mut i:i32=0;i<3;i+=1) { if(i==42){return 2;} }
    goto done;
    label done: {}
    return (true?Count:0)==88 ? 0:3;
})");
    auto result = success(s);
    CHECK(result.find("n = size") != std::string::npos);
    CHECK(result.find("i < 3") != std::string::npos);
    CHECK(result.find("true ? 88i32 : 0") != std::string::npos);
    error("fn a()->void {let1 x:i32=1;let1 x:i32=2;}", D::err_duplicate_name);
    error("fn a()->void {let x:i32=1;let1 x:i32=2;}", D::err_duplicate_name);
    error("let1 a:i32=3;fn a()->void {}", D::err_duplicate_name);
    error("fn a()->void{for(let mut i:i32=0;i<3;i+=1){let x:i32=@i;}}", D::err_preparation_value);
}
TEST(stage_call_limits) {
    auto result = success(
        expand("fn r<>(n:i32)->i32 {if(n==0){return 42;}return r(n-1);} let result:i32=@r(511);"));
    CHECK(result.find("let result: i32 = 42;") != std::string::npos);
    CHECK(result.find("__huc_r_") == std::string::npos);
    error("fn r<>(n:i32)->i32 {if(n==0){return 42;}return r(n-1);} let result:i32=@r(512);",
          D::err_eval_call_depth);
    auto fail = expand("while1(true){}", 150);
    CHECK(!fail.succeeded() && fail.diagnostics().back().id == D::err_eval_limit);
}
TEST(stage_pointer_bounds) {
    error("fn f()->i32{let a:i32[2][2]=[[1,2],[3,4]];return a[0][2];} let1 r:i32=f();",
          D::err_eval_bounds);
    error("struct S{let a:i32[2];let b:i32;}fn f()->i32 {let s:S=S([1,2],3);return s.a[2];}let1 "
          "r:i32=f();",
          D::err_eval_bounds);
    error("fn f()->i32{let x:i32=1;let p:i32* = &x;return ptr_as<u8*>(&p)[0];}let1 r:i32=f();",
          D::err_eval_representation);
    error("fn f()->i32{let a:u8[8]=[0,0,0,0,0,0,0,0];return *ptr_as<i32*>(&a[1]);}let1 r:i32=f();",
          D::err_eval_alignment);
}
TEST(stage_compiler_objects) {
    auto s = expand(R"(
struct [norelocate] Pin {
    let value:i32;
    let mut at:Pin*;
    fn init(&mut self,n:i32) : value=n {self.at=&self;}
}
fn valid(pin:Pin)->bool{return pin.at==&pin;}
let1 mapped:bool=valid(Pin(42));
enum Color:u8 { green=1, blue=2 }
let1 c: Color = Color::green;
let1 mut x: i32=2;
let1 p: mut i32* = &x;
let1 y: i32 = *p;
let1 ok: bool = c==Color::green;
fn inc<>()->i32{x+=1;return x;}
let1 a:i32=inc();
let1 b:i32=inc();
fn main()->i32 {return mapped&&ok&&y==2&&x==4 ? 0:1;}
)");
    auto text = success(s);
    CHECK(text.find("true && true && 2i32 == 2 && 4i32 == 4") != std::string::npos);
    error("let1 mut c:i32=0; fn f()->i32 {return c;} let1 x:i32=f();", D::err_compiler_mutable);
}
TEST(stage_runtime_demand) {
    Huc1ExpandRequest r;
    r.root = "entry.huc1";
    r.overlays[r.root] = "module root;import1 lib; fn main()->i32{return @lib::read();}";
    r.overlays["lib.huc1"] = "module lib;pub fn read()->i32{return 42;}";
    auto result = success(huc1_expand(r));
    CHECK(result.find("return 42;") != std::string::npos);
    CHECK(result.find("read") == std::string::npos);
    r.overlays[r.root] = "module root;import1 lib; fn main()->i32{return lib::read();}";
    auto fail = huc1_expand(r);
    CHECK(!fail.succeeded() && fail.diagnostics().front().id == D::err_phase_import);
}
TEST(stage_accepted_examples) {
    for (auto file :
         {"abstract-base-queries", "array-inference", "completeness-contexts",
          "declarations-and-impl", "expression-arguments", "variadics", "code-builders"}) {
        Huc1ExpandRequest r;
        r.root = std::filesystem::path(HUC_TEST_ROOT "/docs/huc1/examples") /
                 (std::string(file) + ".huc1");
        auto text = success(huc1_expand(r));
        for (auto level : {OptimizationLevel::O0, OptimizationLevel::O2}) {
            test::Program program(level);
            program.source(text);
            program.compile();
            CHECK(program.run().empty());
        }
    }
}
TEST(stage_compiler_repreparation) {
    auto text = success(expand(R"(
let1 mut fast: bool = true;
fn mode<>() -> i32 { if1 (fast) { return 1; } else { return 2; } }
fn local<>() -> i32 {let1 mut k:i32=1; k+=1; return k;}
fn twice<>() -> i32 {
    let a:i32 = mode<>();
    fast = false;
    let b:i32 = mode<>();
    return a*10+b;
}
fn main()->i32 {
    let a:i32=@twice();
    let b:i32=@local();
    let c:i32=@local();
    return a==12&&b==2&&c==2 ? 0:1;
})"));
    CHECK(text.find("a: i32 = 12;") != text.npos);
    CHECK(text.find("b: i32 = 2;") != text.npos);
    CHECK(text.find("c: i32 = 2;") != text.npos);
    CHECK(text.find("__huc_") == text.npos);
}
TEST(stage_distinct_modules) {
    Huc1ExpandRequest request;
    request.root = "app.huc1";
    request.overlays["shapes.huc1"] = R"(
module shapes;
struct Point {let x:i32;let y:i32;let z:i32;}
pub type Small=u8;
pub fn bytes<T:auto>()->usize{return size_of<T>();}
pub fn width<T:auto>()->i32{return 0;}
pub fn width<><u8>()->i32{return 1;}
pub fn id<T:auto>(x:T)->T{return x;}
pub struct Box<T:auto>{let value:T;}
)";
    request.overlays[request.root] = R"(
module app;
import shapes as lib;
struct Point {let n:i32;}
fn main()->i32 {
 let p:Point=Point(42);
 let q: auto = lib::id(p);
 let b: lib::Box<Point> = lib::Box<Point>(p);
 if(lib::width<lib::Small>()!=1){return 2;}
 return q.n==42 && b.value.n==42 && lib::bytes<Point>()==4 ? 0 : 1;
})";
    auto text = success(huc1_expand(request));
    test::Program program(OptimizationLevel::O0);
    program.source(text);
    program.compile();
    CHECK(program.run().empty());
}
TEST(stage_specialization_order) {
    error("fn f<T:auto>()->i32{return 1;}fn before()->i32{return f<u8>();}"
          "fn f<><u8>()->i32{return 2;}",
          D::err_late_specialization);
    error("struct Tuple<Types:meta::Args>{} struct Tuple<T:auto><T,T>{}"
          "struct Tuple<Rest:meta::Args><i32,Rest>{}",
          D::err_specialization_overlap);
    auto concrete = success(expand(R"(
fn depth<T:auto>()->i32{return 0;}
fn depth<A:auto><A*>()->i32{return 1;}
fn depth<A:auto><A**>()->i32{return 2;}
fn main()->i32{return depth<i32**>()==2?0:1;})"));
    CHECK(concrete.find("return 2;") != concrete.npos);
    error("fn grow<N:i32>()->i32{return grow<N+1>();}fn main()->i32{return grow<0>();}",
          D::err_eval_limit);
}
TEST(stage_phase_example) {
    Huc1ExpandRequest r;
    r.root = HUC_TEST_ROOT "/docs/huc1/examples/phases.huc1";
    r.import_roots = {HUC_TEST_ROOT "/tests/stage"};
    auto text = success(huc1_expand(r));
    test::Program program(OptimizationLevel::O0);
    program.source(text);
    program.compile();
    test::success(driver::link(program.options));
    auto result = driver::execute({program.options.output.string()});
    CHECK(result.status == 43);
    CHECK(result.message ==
          "42 42 42\n5\nvalue\nnon-null pointer\ntrue\n4\n0\n45\ndiagnostic\n0\n1\n2\n0\n1\n2\n");
}
TEST(stage_builder_identity) {
    error(R"(
fn1 show(x:i32){return meta::local { let y:i32=$x; };}
fn main()->i32{
    let n:i32=1;
    let1 saved:meta::Code=#show(n);
    {let n:i32=2;#saved;}
    return 0;
})",
          D::err_capture_scope);
    error(R"(fn1 twice(b:meta::Block){return meta::local {$b $b};}
fn main()->i32{ #twice(); return 0;})",
          D::err_block_attachment);
    error(
        "fn join<Types:meta::Args>(args:Types)->void{}fn main()->i32{join<i32>(1,true);return 0;}",
        D::err_phase_arguments);
    error("fn1 tag<Types:meta::Args>(x:Types){return meta::local{};}#tag<i32>(1,true);",
          D::err_phase_arguments);
}
TEST(stage_method_activations) {
    auto text = success(expand(R"(
struct Box<T:auto> {
    let mut v:T;
    fn get(&self)->T{
        if1(meta::for_program()){return self.v;}else{return self.v+1;}
    }
    fn spare(&self)->void{ @meta::error("unused"); }
}
struct Read {
    let mut v:i32;
    fn init(&mut self){if1(meta::for_program()){self.v=10;}else{self.v=20;}}
    fn get(&self)->i32{if1(meta::for_program()){return self.v+1;}else{return self.v+2;}}
}
fn one()->i32{if1(meta::for_program()){return 1;}else{return 2;}}
fn both<>()->i32{let f:fn()->i32=one;let b:Read=Read();return f()*100+b.get();}
fn main()->i32{
    let1 k:i32=Box<i32>(3).get();
    let b:Box<i32>=Box<i32>(3);
    return b.get()*10+k==34 && @both()==222 && both()==111?0:1;
})"));
    CHECK(text.find("spare") == text.npos);
    test::Program program(OptimizationLevel::O0);
    program.source(text);
    program.compile();
    CHECK(program.run().empty());
    error("let limit<T:auto>{let limit:} fn f()->i32{return limit<i32>;}",
          D::err_generic_let_result);
    error("struct S; let1 early:bool=is_copyable<S>();struct S{fn drop(&mut self)->void{}}",
          D::err_early_answer);
}
TEST(stage_compiler_owners) {
    auto text = success(expand(R"(
let1 mut log:i32=0;
struct Guard<T:auto>{
    let id:T;
    fn drop(&mut self)->void{if1 (!meta::for_program()){log=log*10+self.id;}}
}
fn main()->i32{
    let1 mut seen:i32=9;
    { let1 a:Guard<i32>=Guard<i32>(1); let1 b:Guard<i32>=Guard<i32>(2); seen=log; }
    return seen==0 && log==21 ? 0:1;
})"));
    CHECK(text.find("0i32 == 0 && 21i32 == 21") != text.npos);
    auto result = success(expand(R"(
fn fresh<>()->mut i32*{
    let data:mut i32* =meta::allocate<i32>(2);
    init_at(data,13);
    init_at(data+1,29);
    return data;
}
fn main()->i32{
    let1 p:mut i32* =fresh();
    let1 a:i32=p[0]+p[1];
    @meta::deallocate<i32>(p,2);
    return a-42;
})"));
    CHECK(result.find("42i32 - 42") != result.npos);
    error("fn bad<>()->void{let p:mut i32* =meta::allocate<i32>(3);}@bad();", D::err_eval_leak);
    error("fn bad<>()->void{let p:mut i32* "
          "=meta::allocate<i32>(3);meta::deallocate<i32>(p,2);}@bad();",
          D::err_eval_deallocate);
    error("struct S{fn drop(&mut self)->void{}}fn bad<>()->void{let p:mut S* "
          "=meta::allocate<S>(1);init_at(p,S());meta::deallocate<S>(p,1);}@bad();",
          D::err_eval_live_slot);
}
TEST(stage_recursive_standard_container) {
    auto text = success(expand(R"(
import std;
struct Node {
    let mut children:std::Vector<Node>;
    let mut id:i32;
}
fn main()->i32{
    let mut root:Node;
    root.children.push(Node());
    return root.children.size()==1?0:1;
})"));
    CHECK(text.find("struct Node;") < text.find("struct __huc_Vector_"));
    CHECK(text.find("struct __huc_Vector_") < text.find("struct Node {"));
    CHECK(text.find("fn view(") == text.npos);
}
TEST(stage_builder_execution) {
    auto text = success(expand(R"(
fn keep(i:i32)->bool{return i%2==0;}
fn1 sequence<Count:i32>(prefix:meta::Name){
    let mut code:meta::Code=meta::local {};
    for(let mut i:i32=0;i<Count;i+=1){
        if(keep(i)){
            code=meta::local { $code let $prefix$i:i32=$i; };
        }
    }
    return code;
}
fn main()->i32{#sequence<6>(.x);return x0+x2+x4==6?0:1;}
)"));
    CHECK(text.find("let x4: i32") != text.npos);
    CHECK(text.find("x3") == text.npos);
    CHECK(text.find("meta::") == text.npos);
    test::Program program(OptimizationLevel::O0);
    program.source(text);
    program.compile();
    CHECK(program.run().empty());
}
TEST(stage_private_library) {
    auto text = success(expand(R"(
import std;
fn total<>()->usize{
    let mut names:std::Vector<std::String>;
    names.push(std::String("aa"));
    names.push(std::String("abc"));
    let mut total:usize=0;
    #std::each(names.view(),.s):{total+=s->size();}
    return total;
}
fn main()->i32 {return @total()==5?0:1;}
)"));
    CHECK(text.find("module std") == text.npos);
    CHECK(text.find("extern") == text.npos);
    CHECK(text.find("5u64") != text.npos);
    CHECK(text.find("Vector") == text.npos);
}
TEST(stage_source_position) {
    auto text = success(expand(R"(fn1 place(body:meta::Block){
    return meta::local {let pos:u32=source_line();$body};
}
fn main()->i32{
    #place():{
        if(source_line()!=7){return 1;}
    }
    return pos==6?0:2;
})"));
    CHECK(text.find("6u32") != text.npos);
    CHECK(text.find("7u32") != text.npos);
}
TEST(stage_saved_module_views) {
    Huc1ExpandRequest r;
    r.root = "main.huc1";
    r.overlays["lib.huc1"] = R"(module lib;
pub let1 mut width:usize=4;
pub struct Buffer<T:auto>{let mut data:T[width];}
pub fn read<>()->usize{return width;}
pub fn next<N:i32>()->usize{width+=1;return width;})";
    r.overlays[r.root] = R"(module app;
import lib;
lib::width=64;
struct Use{let mut b:lib::Buffer<u8>;}
fn main()->i32{
    return size_of<Use>()==4 && lib::read()==4 && @lib::read()==64 &&
           lib::next<1>()==5 && lib::next<2>()==5 ? 0:1;
})";
    auto text = success(huc1_expand(r));
    test::Program program(OptimizationLevel::O0);
    program.source(text);
    program.compile();
    CHECK(program.run().empty());
}
// A later import replaces the whole value. What only the earlier version owned is gone
// with it, and a leak inside of one module still counts.
TEST(stage_replaced_owners) {
    Huc1ExpandRequest r;
    r.root = "main.huc1";
    r.overlays["shared.huc1"] = R"(module shared;
import std;
pub let1 mut title:std::String=std::String();
pub let1 mut rows:std::Vector<std::String>=std::Vector<std::String>();
pub let1 mut raw:mut i32* =null;
pub fn fresh<>()->mut i32*{return meta::allocate<i32>(2);}
pub fn add<>(text:c8*)->void{rows.push(std::String(text));}
pub fn change<>(text:c8*)->void{rows.slots[0]=std::String(text);}
pub fn1 name(n:meta::Name){title=n.str();return meta::local{};}
@add("one");@add("two");)";
    r.overlays["first.huc1"] = R"(module first;
import shared;
#shared::name(.storm);
@shared::change("a longer first row");
pub let1 kept:c8* =shared::title.data();
pub fn value()->i32{return 1;})";
    auto second = std::string(R"(module second;
import first;
import shared;
#shared::name(.calm);
@shared::change("second");
pub fn value()->i32{return first::value()+1;})");
    r.overlays["second.huc1"] = second;
    r.overlays[r.root] = R"(module app;
import first;
import second;
fn size<>()->usize{return shared::title.size()+shared::rows.view().get(0)->size();}
fn letter<>()->i32{return as<i32>(first::kept[0]);}
fn main()->i32{return @size()==10&&@letter()==115&&second::value()==2?0:1;})";
    r.overlays[r.root].insert(r.overlays[r.root].find("import first;"), "import shared;");
    auto text = success(huc1_expand(r));
    test::Program program(OptimizationLevel::O0);
    program.source(text);
    program.compile();
    CHECK(program.run().empty());
    r.overlays["second.huc1"] = second + "shared::raw=shared::fresh();";
    auto fail = huc1_expand(r);
    CHECK(!fail.succeeded() && fail.diagnostics().front().id == D::err_eval_leak);
}
TEST(stage_method_permissions) {
    auto text = success(expand(R"(
struct Box<T:auto>{
    let mut value:T;
    fn data<>(&mut? self)->mut<self> T*{return &self.value;}
    fn get(&self)->T;
}
impl Box<T:auto>{fn get(&self)->T{return self.value;}}
fn main()->i32{
    let mut a:Box<i32>=Box<i32>(2);
    let b:Box<i32>=Box<i32>(40);
    let p:Box<i32>* = &b;
    let x:mut i32* =a.data();
    let y:i32* =p->data();
    *x+=*y;
    return a.get()-42;
})"));
    test::Program program(OptimizationLevel::O0);
    program.source(text);
    program.compile();
    CHECK(program.run().empty());
}
TEST(stage_external_specialization) {
    Huc1ExpandRequest r;
    r.root = "main.huc1";
    r.overlays["lib.huc1"] =
        "module lib;pub fn1 make<T:auto>(item:T){return meta::local {return 1;};}";
    r.overlays[r.root] = R"(module app;
import lib;
struct Point{let x:i32;}
specialize lib
fn1 make<><app::Point>(item:app::Point){return meta::local {return $item.x;};}
fn read(p:Point)->i32{#lib::make(p);}
)";
    auto code = success(huc1_expand(r));
    CHECK(code.find("return p.x;") != code.npos);
    r.overlays[r.root] = R"(module app;import lib;
specialize lib fn1 make<><u8>(item:u8){return meta::local{};})";
    auto rejected = huc1_expand(r);
    CHECK(!rejected.succeeded() &&
          rejected.diagnostics().front().id == D::err_specialization_owner);
}
TEST(stage_construction_time) {
    auto code = success(expand(R"(
let1 mut calls:i32=0;
fn1 digits() {
    let mut code:meta::Code=meta::local {};
    for(let mut i:i32=0;i<3;i+=1){
        calls+=1;
        code=meta::local {$code n=n*10+$calls;};
    }
    return code;
}
fn1 unused(){meta::error("not selected");}
fn1 wide<On:bool>(){if1(On){return meta::local {align(16)};}else{return meta::local {};}}
struct [#wide<true>()] A {let mut x:i32;}
struct [#wide<false>()] B {let mut x:i32;}
fn main()->i32{
    let mut n:i32=0;
    #(true?#digits():#unused());
    return n==123 && align_of<A>()==16 && align_of<B>()==4?0:1;
})"));
    test::Program program(OptimizationLevel::O0);
    program.source(code);
    program.compile();
    CHECK(program.run().empty());
    error("fn1 b(){let k:meta::Code[1]=[meta::local {}];return k[0];}#b();",
          D::err_builder_storage);
    error("fn1 b(){let k:meta::Code;return k;}#b();", D::err_builder_storage);
    error("fn f(code:meta::Code)->void{}", D::err_builder_storage);
    error("struct Key{let p:i32*;}fn f<K:Key>()->void{}fn g()->void{f<Key(null)>();}",
          D::err_binder);
}
TEST(stage_external_state) {
    Huc1ExpandRequest r;
    r.root = "demo.huc1";
    r.overlays[r.root] =
        "module demo;import lib;import app;fn f()->i32{return lib::read<app::Point>();}";
    r.overlays["lib.huc1"] = R"(module lib;
pub fn width<T:auto>()->i32{return 0;}
pub fn read<T:auto>()->i32{let1 n:i32=width<T>();return n;})";
    auto base = std::string(R"(module app;
import lib;
pub struct Point {}
let1 mut local:i32=8;
let1 ptr:mut i32* = &local;
specialize lib fn width<><app::Point>()->i32{)");
    r.overlays["app.huc1"] = base + "return *app::ptr;}";
    CHECK(success(huc1_expand(r)).find("return 8;") != std::string::npos);
    r.overlays["app.huc1"] = base + "*app::ptr=42;return *app::ptr;}";
    auto fail = huc1_expand(r);
    CHECK(!fail.succeeded() && fail.diagnostics().front().id == D::err_state_read_only);
    CHECK(render(fail.diagnostics().front(), fail.sources()).find("__huc_") == std::string::npos);
}
TEST(stage_literal_destinations) {
    auto text = success(expand(R"(
struct Sink {
    let mut k:i32;
    fn init(&mut self,x:u8){self.k=1;}
    fn init(&mut self,x:i32){self.k=2;}
}
struct Only {let n:u8;}
let1 byte:u8=171;
fn [inline] id<T:auto>(x:T)->T{return x;}
fn main()->i32{
    let value:i32=@id(9);
    let wider:u32=byte;
    let x:u8=(byte<<4)>>4;
    let n:auto=~0+(1<<64);
    let choose:Sink=Sink(byte);
    let short:Only=Only(byte);
    let ch:c8=@as<c8>(65);
    return choose.k==1 && short.n==byte && x==11 && id(value)==9 ?0:1;
})"));
    CHECK(text.find("let value: i32 = 9;") != text.npos);
    CHECK(text.find("let wider: u32 = 171u8;") != text.npos);
    CHECK(text.find("171u8 << 4 >> 4") != text.npos);
    CHECK(text.find("18446744073709551615;") != text.npos);
    CHECK(text.find("Sink(171u8)") != text.npos);
    CHECK(text.find("Only(171)") != text.npos);
    CHECK(text.find("'\\x41'") != text.npos);
    CHECK(text.find("// fn id<i32>(x: i32) -> i32") != text.npos);
    test::Program program(OptimizationLevel::O0);
    program.source(text);
    program.compile();
    CHECK(program.run().empty());
}
TEST(stage_shared_call_depth) {
    std::string start = "fn descend<>(n:i32)->i32{if(n==0){return 42;}return descend(n-1);}";
    for (int n : {510, 511}) {
        auto count = std::to_string(n);
        auto builder = start + "fn1 run(){let n:i32=descend(" + count +
                       ");return meta::local {return $n-42;};}"
                       "fn main()->i32{#run();}";
        auto cleanup = start +
                       "struct Guard{fn drop(&mut self)->void{if1(!meta::for_program()){descend(" +
                       std::to_string(n - 1) +
                       ");}}}fn run<>()->i32{let mut g:Guard;return 0;}"
                       "fn main()->i32{return @run();}";
        for (auto &test : {builder, cleanup}) {
            if (n == 510)
                success(expand(test));
            else
                error(test, D::err_eval_call_depth);
        }
    }
}
TEST(stage_receiver_overloads) {
    auto text = success(expand(R"(
struct Sum{
    let mut n:i32;
    fn twice(&mut self)->void{self.add(self.n);}
    fn add(&mut self,x:i32)->void{self.n+=x;}
    fn add(&mut self,x:bool)->void{self.n+=x?10:0;}
}
impl Sum{fn add(&mut self,x:i64)->void{self.n+=as<i32>(x)+1;}}
fn run<>()->i32{
    let mut s:Sum;
    s.add(5);
    s.add(true);
    s.add(5i64);
    s.twice();
    return s.n;
}
fn main()->i32{return run()==42 && @run()==42?0:1;}
)"));
    test::Program program(OptimizationLevel::O0);
    program.source(text);
    program.compile();
    CHECK(program.run().empty());
    error("struct S{fn f(&self,x:i32)->void{} fn f(&mut self,x:i32)->void{}}",
          D::err_overload_conflict);
    error("struct S{fn init(&mut self):late=2{}let mut late:i32;}", D::err_init_entry);
    error("fn f(x:u8)->void{}fn f(x:u16)->void{}fn g()->void{f(1);}", D::err_ambiguous_call);
}
TEST(stage_overload_ranking) {
    auto text = success(expand(R"(
struct [base] A{}
struct [base] B:A{}
struct C:B{}
fn get(a:A*)->i32{return 1;}
fn get(a:B*)->i32{return 2;}
fn get(a:mut B*)->i32{return 3;}
fn get(x:u8)->i32{return 4;}
fn get(x:u16)->i32{return 5;}
fn get(x:u8[1])->i32{return 6;}
fn get(x:u16[1])->i32{return 7;}
fn main()->i32{
    let mut c:C;
    let d:C=C();
    return get(&c)==3 && get(&d)==2 && get(150+150)==5 &&
        get([300])==7 && @get(300)==5?0:1;
}
)"));
    test::Program program(OptimizationLevel::O0);
    program.source(text);
    program.compile();
    CHECK(program.run().empty());
}
TEST(stage_function_arguments) {
    auto text = success(expand(R"(
fn choose<T:auto>(x:T)->T{if1(meta::for_program()){return x+1;}else{return x+2;}}
fn apply<F:auto>(n:i32)->i32{return F(n);}
fn typed<F:fn(i32)->i32>(n:i32)->i32{return F(n);}
fn calculate<K:i32>()->i32{if1(meta::for_program()){@meta::error("wrong role");}return K;}
fn invoke<F:auto>()->i32{return F();}
fn main()->i32{
    let1 callback:fn(i32)->i32=choose<i32>;
    let a:i32=@apply<callback>(40);
    let b:i32=apply<choose<i32>>(41);
    let c:i32=typed<choose<i32>>(41);
    return a+b+c+@invoke<calculate<42>>()-168;
}
)"));
    CHECK(text.find("calculate") == text.npos);
    test::Program program(OptimizationLevel::O0);
    program.source(text);
    program.compile();
    CHECK(program.run().empty());
}
TEST(stage_c_declaration_views) {
    error(R"(
fn bytes<T:auto>()->usize{return size_of<T>();}
fn relay<T:auto>()->usize{return bytes<T>();}
extern "C" {struct node;}
type Node=c::struct_node;
fn early()->usize{return relay<Node>();}
extern "C" {struct node{int x;};}
fn ready()->usize{return relay<Node>();}
)",
          D::err_c_incomplete);
    error(R"(
extern "C" {struct node;}
fn bytes<>()->usize{return size_of<c::struct_node>();}
extern "C" {struct node{int x;};}
fn ready()->usize{return bytes<>();}
)",
          D::err_c_incomplete);
    success(expand(R"(
fn empty<T:auto>(p:T*)->bool{return p==null;}
extern "C" {struct node;}
fn early()->bool{return empty<c::struct_node>(null);}
extern "C" {struct node{int x;};}
)"));
    error(R"(extern "C" {struct {struct {int n;} nested;} g;}
fn main()->i32{let v:auto=c::g.nested;return v.n;})",
          D::err_foreign_spelling);
}
// The builder knows nothing about the record. Only the caller reads it.
TEST(stage_argument_c_context) {
    const std::string lib = R"(module lib;
extern "C" {struct Pair;}
pub fn1 up<T:auto>(body:meta::Block,i:meta::Name,end:T){
    return meta::local{for(let mut $i:$T=0;$i<$end;$i+=1){$body}};
}
pub fn1 twice<T:auto>(body:meta::Block,i:meta::Name,end:T){
    return meta::local{#lib::up(.$i,$end+$end):{$body}};
}
pub fn1 sum<Types:meta::Args>(to:meta::Name,args:Types){
    let mut all:meta::Code=meta::local{0};
    for1(let1 mut i:usize=0;i<Types.size();i+=1){{all=meta::local{$all+$args[i]};}}
    return meta::local{let $to:i32=$all;};
}
pub fn1 bytes(to:meta::Name,p:mut c::struct_Pair*){
    return meta::local{let $to:bool=$p==null&&size_of<c::struct_Pair>()==8;};
}
)";
    const std::string app = R"(module app;
import lib;
extern "C" {
    struct Pair {int a;int b;};
    struct Outer {struct Pair in;struct Pair *at;};
}
fn1 here(n:i32){return meta::local{let mut __q:c::struct_Pair;__q.a=$n;__q.b=0;
    #lib::up(.k,__q.a):{total+=10;}};}
fn main()->i32{
    let mut p:c::struct_Pair;p.a=3;p.b=2;
    let mut o:c::struct_Outer;o.in=p;o.at=&p;
    let mut total:i32=0;
    #lib::up(.i,p.a):{total+=i;}
    #lib::up(.i,o.in.b):{total+=i;}
    #lib::up(.i,o.at->a):{#lib::up(.k,p.b):{total+=k;}}
    #lib::twice(.i,(&p)->b):{total+=i;}
    #here(2);
)";
    auto request = [&](std::string_view last) {
        Huc1ExpandRequest r;
        r.root = "app.huc1";
        r.overlays["lib.huc1"] = lib;
        r.overlays[r.root] = app + std::string(last);
        return huc1_expand(r);
    };
    test::Program program(OptimizationLevel::O0);
    program.source(success(request("#lib::sum(.more,p.a,o.at->b);return total+more-38;}")));
    program.compile();
    CHECK(program.run().empty());
    // Code of the builder itself still uses the headers of its own file.
    auto own = request("#lib::bytes(.same,&p);return same?1:0;}");
    CHECK(!own.succeeded());
    CHECK(own.diagnostics().back().id == D::err_c_incomplete);
}
TEST(stage_c_typedef) {
    Huc1ExpandRequest r;
    r.root = "demo.huc1";
    r.overlays["lib.huc1"] = R"(module lib;pub fn same<T:auto>(p:T*)->T*{return p;})";
    r.overlays[r.root] = R"(module app;
import lib;
extern "C" {
    typedef struct {int x;int y;} Pair;
    static inline Pair make(int x){return (Pair){x,x};}
}
fn main()->i32{
    let p:auto=c::make(42);
    let q:auto=lib::same(&p);
    return q->x-42;
}
)";
    auto text = success(huc1_expand(r));
    CHECK(text.find("let p: c::Pair") != text.npos);
    CHECK(text.find("app::__huc_c_") != text.npos);
    test::Program program(OptimizationLevel::O0);
    program.source(text);
    program.compile();
    CHECK(program.run().empty());
}
TEST(stage_transitive_c_layout) {
    Huc1ExpandRequest r;
    r.root = "app.huc1";
    r.overlays["box.huc1"] = R"(module box;
extern "C" {struct pair;}
pub struct Box<T:auto>{let mut v:T;fn sum(&self)->i32{return self.v.x+self.v.y;}}
pub fn bytes<T:auto>()->usize{return size_of<T>();})";
    r.overlays["consumer.huc1"] = R"(module consumer;
import box;
pub fn first<T:auto>(b:box::Box<T>*)->i32{return b->v.x;})";
    r.overlays[r.root] = R"(module app;
import box;
import consumer;
extern "C" {struct pair{int x;int y;};}
fn main()->i32 {
    let mut p:c::struct_pair;
    p.x=20;p.y=22;
    let b:box::Box<c::struct_pair>=box::Box<c::struct_pair>(p);
    return consumer::first(&b)==20 && b.sum()==42 && box::bytes<c::struct_pair>()==8?0:1;
})";
    auto text = success(huc1_expand(r));
    CHECK(text.find("type __huc_view_") != text.npos);
    for (auto level : {OptimizationLevel::O0, OptimizationLevel::O2}) {
        test::Program app(level);
        app.source(text);
        app.compile();
        CHECK(app.run().empty());
    }
}
TEST(stage_ambiguous_delimiters) {
    auto text = success(expand(R"(
let1 count:i32=3;
let1 y:i32=50;
struct S{
    let mut x:bool;let mut y:bool;
    fn init(&mut self,a:i32,b:i32):x=a<b,y=b>a{}
}
fn all<T:auto>(a:T,b:T)->bool{return a&&b;}
fn both(a:bool)->i32{return 1;}
fn both(a:bool,b:bool)->i32{return 2;}
fn1 add(a:bool,b:bool){return meta::local{if($a){n+=1;}if($b){n+=2;}};}
fn position(limit:i32,other:i32)->bool{return @count<limit&&other>(5);}
fn main()->i32{
    let a:i32=1;let b:i32=2;let s:S=S(a,b);let mut n:i32=0;
    #add(a<b,b>a);
    return s.x && s.y && all(a<b,b>a) && both(a<b,b>(a))==2 &&
            n==3 && position(4,6) ? 0:1;
})"));
    test::Program app(OptimizationLevel::O0);
    app.source(text);
    app.compile();
    CHECK(app.run().empty());
}
TEST(stage_virtual_callback_kinds) {
    auto text = success(expand(R"(
struct [virtual] Widget{fn [virtual] value(&self)->i32{return 10;}}
struct Item:Widget{fn init(&mut self):Widget(){}fn [override] value(&self)->i32{return 32;}}
type Slot=fn [virtual](Widget*)->i32;
type Exact=fn(Widget*)->i32;
fn apply<F:auto>(w:Widget*)->i32{return F(w);}
fn both<>()->i32{
    let1 read:Slot=Widget::value;
    let1 base:Exact=Widget::value;
    let item:Item=Item();
    return apply<read>(&item)+apply<base>(&item);
}
fn main()->i32{return both()==42 && @both()==42?0:1;}
)"));
    test::Program app(OptimizationLevel::O0);
    app.source(text);
    app.compile();
    CHECK(app.run().empty());
}
TEST(stage_staged_positions) {
    auto text = success(expand(R"(
fn position<>(use_line:bool)->u32{
    if(use_line){return staged_line();}
    return 42;
}
let1 quiet:bool=false && (staged_line()!=0u32);
fn main()->i32{return @position(false)==42 && !quiet && staged_line()>0 ?0:1;}
)"));
    CHECK(text.find("staged_line() > 0") != text.npos);
    error("fn f<>()->c8*{return staged_file();}let1 x:c8* =f();", D::err_eval_staged_position);
    error("let1 n:u32=staged_line();", D::err_eval_staged_position);
    error("let n:u32=staged_line();let1 value:u32=n;", D::err_eval_runtime);
}
TEST(stage_known_data) {
    auto text = success(expand(R"(
struct Point{let x:i32;let y:i32;}
let table:Point[2]=[Point(1,2),Point(22,20)];
fn sum<>()->i32{return table[1].x+table[1].y;}
fn main()->i32{return @sum()-42;}
)"));
    CHECK(text.find("return 42i32 - 42;") != text.npos);
    error("let n:i32=9;let1 p:i32* = &n;", D::err_eval_runtime);
}
TEST(stage_packed_fields) {
    auto result = expand(R"(
struct [pack(1)] Flags{
    let [bits(3)] mut a:i32;
    let [bits(9)] mut b:u32;
    let [bits(4)] mut c:u32;
}
fn make<>()->Flags {
    let mut x:Flags=Flags(-3,257,11);
    x.c+=2;
    return x;
}
let1 flags:Flags=make();
fn main()->i32{
    let x:Flags=make();
    return x.a==@flags.a && x.b==@flags.b && x.c==@flags.c?0:1;
}
)");
    auto text = success(result);
    CHECK(result.globals().size() == 1);
    auto value = result.globals().front();
    CHECK(value.child_count == 3);
    CHECK(value.child(0)->value == "-3");
    CHECK(value.child(1)->bits == 257);
    CHECK(value.child(2)->bits == 13);
    test::Program program(OptimizationLevel::O0);
    program.source(text);
    program.compile();
    CHECK(program.run().empty());
}
} // namespace

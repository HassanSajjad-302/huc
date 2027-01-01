#include "support/Staging.h"
#include <set>

namespace {
using namespace huc;
using namespace test::staging;

const std::string resource = R"(
struct Resource {
    let mut n:i32;
    fn init(&mut self):n=0{}
    fn init(&mut self,n:i32):n=n{}
    fn drop(&mut self)->void{self.n=0;}
}
fn destroy(p:mut Resource*)->void{drop_at(p);}
fn read(p:i32*)->i32{return *p;}
)";

void evaluates(std::string text, int n) {
    auto printed = success(expand(text + "\nlet answer:i32=@test();"));
    CHECK(printed.find("let answer: i32 = " + std::to_string(n) + ";") != std::string::npos);
}
TEST(stage_lifetime_through_alias) {
    auto prefix =
        resource + "fn test()->i32{let mut x:Resource=Resource(3);let p:i32* = &x.n;destroy(&x);";
    error(prefix + "return 0;} let1 n:i32=test();", D::err_eval_empty_drop);
    error(prefix + "return read(p);} let1 n:i32=test();", D::err_eval_inactive);
    evaluates(prefix + "init_at(&x,Resource(42));return read(p);}", 42);
    evaluates(resource + R"(
fn test()->i32{
    let mut x:Resource=Resource(42);
    let p:i32* = &x.n;
    x.[active]=false;
    let n:i32=read(p);
    x.[active]=true;
    return n;
})",
              42);
    error(resource + R"(
fn test()->i32{let [noinit] mut x:Resource;x.[active]=true;return x.n;}
let1 n:i32=test();
)",
          D::err_eval_inactive);
    error(resource + R"(
fn assign(a:mut Resource*,b:mut Resource*)->void{*a=take *b;}
fn test()->i32{let mut x:Resource;assign(&x,&x);return x.n;}
let1 n:i32=test();
)",
          D::err_eval_overlap);
}

TEST(stage_partial_owners) {
    auto holder = resource + R"(
struct Holder {let mut x:Resource;fn init(&mut self):x=Resource(7){}}
fn test()->i32{let mut h:Holder;
)";
    error(holder + "destroy(&h.x);return 0;}let1 n:i32=test();", D::err_eval_empty_drop);
    evaluates(holder + "let a:Resource=h.x;h.x=Resource(35);return a.n+h.x.n;}", 42);
    evaluates(holder + "destroy(&h.x);init_at(&h.x,Resource(42));return h.x.n;}", 42);
    error(R"(
struct [norelocate] Pin {let mut x:i32; fn init(&mut self):x=5{} fn drop(&mut self)->void{}}
struct Owner {let [align(8),noinit] mut bytes:u8[16];fn init(&mut self){} fn drop(&mut self)->void{}}
fn test()->i32{
    let mut a:Owner;
    init_at(ptr_as<mut Pin*>(&a.bytes[0]),Pin());
    let b:Owner=take a;
    return ptr_as<Pin*>(&b.bytes[0])->x;
}
let1 n:i32=test();
)",
          D::err_eval_payload);
    error(R"(
struct [virtual] Base {fn [virtual] id(&self)->i32{return 1;}}
struct Derived:Base {let mut n:i32;fn [override] id(&self)->i32{return self.n;}}
fn test()->i32{let mut x:Derived;let p:mut Base* = &x;init_at(p,Base());return x.n;}
let1 n:i32=test();
)",
          D::err_eval_derived_object);
}

// A structure derived without fields has the place and the size of its base. A
// change through a pointer to the base leaves it alive.
TEST(stage_base_parts) {
    const std::string types = R"(
struct [base] A{let mut n:i32;fn init(&mut self,n:i32):n=n{} fn drop(&mut self)->void{}}
struct [base] B:A{fn init(&mut self,n:i32):A(n){} fn get(&self)->i32{return self.n;}}
struct C:B{fn init(&mut self,n:i32):B(n){}}
struct D:B{let mut more:i32;fn init(&mut self,n:i32):B(n),more=2{}}
fn read<T:auto>(p:T*)->i32{return p->n+p->get()+as<B*>(p)->get()+as<A*>(p)->n;}
)";
    for (auto change : {
             "*as<mut A*>(&x)=A(5);",
             "*as<mut B*>(&x)=B(5);",
             "init_at(as<mut A*>(&x),A(5));",
             "init_at(as<mut B*>(&x),B(5));",
             "let part:A= *as<mut A*>(&x);init_at(as<mut A*>(&x),A(part.n+4));",
             "let p:mut A* = &x;p->n=5;",
             "let p:mut B* = &x;p->n=5;",
         })
        for (auto type : {"C", "D"})
            evaluates(types + "fn test()->i32{let mut x:" + type + "=" + type + "(1);" + change +
                          "return read(&x);}",
                      20);
    // Only a part that is not built again is missing.
    error(types + "fn test()->i32{let mut x:C=C(1);let part:A= *as<mut A*>(&x);return read(&x);}"
                  "let1 n:i32=test();",
          D::err_eval_unwritten);
}

// A field can leave its owner on one way only. Then a flag of its own decides
// whether it still has to be destroyed, and the other fields are not touched.
TEST(stage_conditional_parts) {
    const std::string types = R"(
struct Token{let mut log:mut i32*;let mut id:i32;
fn [fieldwise] init(&mut self,log:mut i32*,id:i32);
fn drop(&mut self)->void{*self.log=*self.log*10+self.id;}}
struct Pair{let mut a:Token;let mut b:Token;
fn init(&mut self,mut a:Token,mut b:Token):a=a,b=b{}}
fn eat(t:Token)->bool{return true;}
fn part(mut p:Pair,x:i32)->void{if(x==0){eat(p.a);}}
)";
    struct Case {
        const char *body;
        int first, second;
    };
    for (auto &[body, first, second] : {
             Case{"let t:Token=x==0?p.a:p.b;", 12, 21},
             Case{"if(x==0){let t:Token=p.a;}else{let t:Token=p.b;}", 12, 21},
             Case{"if(x==0){eat(p.a);p.a=Token(log,3);}", 123, 21},
             Case{"if(x==0&&eat(p.b)){eat(p.a);}", 21, 21},
             Case{"for(let mut i:i32=0;i<2;i+=1){if(i==x){eat(p.b);break;}}", 21, 21},
             Case{"for(let mut i:i32=0;i<2;i+=1){let mut q:Pair=Pair(Token(log,3),Token(log,4));"
                  "if(i==x){eat(q.a);}}",
                  344321, 433421},
             Case{"if(x==0){p.a.[active]=false;}", 2, 21},
             Case{"part(p,x);", 12, 21},
         })
        for (int x : {0, 1})
            evaluates(types +
                          "fn run(log:mut i32*,x:i32)->void{let mut p:Pair=Pair(Token(log,1),"
                          "Token(log,2));" +
                          body + "}fn test()->i32{let mut n:i32=0;run(&n," + std::to_string(x) +
                          ");return n;}",
                      x ? second : first);
}

TEST(stage_result_handover) {
    // A marked scalar also leaves the callee before the remaining cleanups.
    error(R"(
struct Touch {
    let at:mut i32*;
    fn drop(&mut self)->void{*self.at+=1;}
}
fn get()->i32{
    let [result] mut n:i32=41;
    let t:Touch=Touch(&n);
    return n;
}
let1 result:i32=get();
)",
          D::err_eval_handover);
    evaluates(resource + R"(
fn make(out:mut i32*)->Resource{
    let [result] mut r:Resource=Resource(21);
    *out=read(&r.n);
    return r;
}
fn test()->i32{let mut n:i32=0;let r:Resource=make(&n);return n+r.n;}
)",
              42);
    evaluates(R"(
struct Count {
    let to:mut i32*;
    let n:i32;
    fn [fieldwise] init(&mut self,to:mut i32*,n:i32);
    fn drop(&mut self)->void{*self.to+=self.n;}
}
fn plus(n:i32)->i32{return n+1;}
fn pass(mut c:Count)->Count{return c;}
fn test()->i32{
    let mut sum:i32=0;
    {let a:Count=Count(&sum,plus(20));let b:Count=pass(Count(&sum,plus(20)));}
    return sum;
}
)",
              42);
    error(resource + R"(
fn make(p:Resource*)->Resource{
    let [result] mut r:Resource=Resource(5);
    r.n=read(&p->n);
    return r;
}
fn build(p:mut Resource*)->void{init_at(p,make(p));}
fn test()->i32{let mut x:Resource;build(&x);return x.n;}
let1 n:i32=test();
)",
          D::err_eval_result_access);
    error(resource + R"(
fn make()->Resource{let [result] mut r:Resource;destroy(&r);return r;}
fn test()->i32{let r:Resource=make();return 0;}
let1 n:i32=test();
)",
          D::err_eval_result_empty);
    std::string saved = R"(
fn make(out:mut (i32*)*)->Resource{
    let [result] mut r:Resource=Resource(21);
    *out= &r.n;
    return r;
}
fn test()->i32{let mut p:i32* = null;let r:Resource=make(&p);return *p+r.n;}
)";
    error(resource + saved + "let1 n:i32=test();", D::err_eval_handover);
    auto fixed = resource;
    fixed.insert(fixed.find("Resource"), "[norelocate] ");
    evaluates(fixed + saved, 42);
}

TEST(stage_nested_result_reservations) {
    // An outstanding outer destination remains reserved while an
    // inner callee is returning another aggregate.
    error(resource + R"(
fn inner(p:Resource*)->Resource{return Resource(read(&p->n));}
fn outer(p:Resource*)->Resource{
    let x:Resource=inner(p);
    return Resource(x.n);
}
fn replace(p:mut Resource*)->void{init_at(p,outer(p));}
fn test()->i32{let mut x:Resource;replace(&x);return x.n;}
let1 n:i32=test();
)",
          D::err_eval_result_access);
    // A sibling subobject is accessible. The reserved slot becomes
    // accessible again immediately after the write-back.
    evaluates(resource + R"(
struct Two {let mut a:Resource; let mut b:Resource;}
fn inner(p:Resource*)->Resource{return Resource(p->n+1);}
fn outer(p:Resource*)->Resource{let r:Resource=inner(p);return Resource(r.n+1);}
fn test()->i32{
    let mut x:Two;
    x.b.n=40;
    x.a=outer(&x.b);
    return x.a.n;
}
)",
              42);
}
TEST(stage_mir_demand) {
    const auto program = resource + R"(
fn consume(v:Resource)->i32{return v.n;}
fn moved()->i32{
    let mut x:Resource;
    let n:i32=consume(old x);
    return n+x.n;
}
)";
    auto wrong = std::string("fn unrelated()->void{let ptr:i32* = 5;}");
    // Evaluating an unrelated expression must not flush a queue of
    // program bodies and change which source error is diagnosed first.
    error(program + wrong, D::err_type_mismatch);
    error(program + "let1 value:i32=1+1;" + wrong, D::err_type_mismatch);
    error(program, D::err_inactive_root);
    error(program + "let1 value:i32=moved();" + wrong, D::err_inactive_root);
    error(resource + R"(
fn twice(p:mut Resource*)->void{drop_at(p);drop_at(p);}
fn test()->i32{let mut r:Resource;twice(&r);return 0;}
let1 n:i32=test();
)",
          D::err_empty_slot);
    Huc1ExpandRequest req;
    req.root = "demo.huc1";
    req.overlays["side.huc1"] = "module side;" + program + "pub fn value()->i32{return 1;}";
    for (auto caller : {"", "let1 n:i32=side::value();"}) {
        req.overlays[req.root] = std::string("module demo;import1 side;") + caller;
        auto result = huc1_expand(req);
        CHECK(!result.succeeded() && result.diagnostics().back().id == D::err_inactive_root);
    }
}
TEST(stage_member_lifetimes) {
    const auto types = resource + R"(
struct Item {let mut a:i32;}
union Slot {let mut a:i32;let mut b:i32;let mut bytes:u8[4];let mut item:Item;let mut obj:Resource;}
union Outer {let mut data:Slot;let mut other:u64;}
fn byte(p:u8*)->i32{return as<i32>(*p);}
fn set(p:mut i32*)->void{*p=42;}
)";
    auto invalid = [&](std::string body, D id) {
        error(types + "fn test()->i32{let mut x:Slot;" + body + "}let1 n:i32=test();", id);
    };
    invalid("let p:i32* = &x.b;x.a=42;return read(p);", D::err_eval_inactive);
    invalid("set(&x.item.a);return x.item.a;", D::err_eval_inactive);
    invalid("x.bytes[1]=20;x.a=42;x.bytes[3]=22;return byte(&x.bytes[1]);", D::err_eval_unwritten);
    invalid("init_at(&x.obj,Resource(42));x.a=1;destroy(&x.obj);return 0;", D::err_eval_empty_drop);
    invalid("init_at(&x.obj,Resource(42));let y:Slot=x;return read(&y.obj.n);",
            D::err_eval_inactive);
    evaluates(types + R"(
fn test()->i32{
    let mut values:Outer[2];
    values[1].data.bytes[1]=20;
    values[1].data.bytes[3]=22;
    let old_values:Outer[2]=values;
    values[1].other=7;
    return byte(&old_values[1].data.bytes[1])+byte(&old_values[1].data.bytes[3]);
})",
              42);
    evaluates(types + "fn test()->i32{let mut "
                      "x:Slot;x.item=Item(42);init_at(&x.item,x.item);return x.item.a;}",
              42);
    const auto word = resource + "union Word {let mut n:i32;let mut at:i32*;}"
                                 "fn test()->i32{let a:i32=42;let mut w:Word;";
    evaluates(word + "w.at= &a;w.n=*w.at;let b:i32=w.n;w.at= &b;return *w.at;}", 42);
    error(word + "let p:i32* = &w.n;w.at= &a;return read(p);}let1 n:i32=test();",
          D::err_eval_inactive);
    evaluates(types + R"(
struct Owner {
    let mut slot:Slot;
    fn init(&mut self){init_at(&self.slot.obj,Resource(42));}
    fn drop(&mut self)->void{drop_at(&self.slot.obj);}
}
fn wrap(mut value:Owner)->Owner{return value;}
fn test()->i32{let x:Owner=wrap(Owner());return x.slot.obj.n;}
)",
              42);
    error(R"(
fn f()->i32{let [noinit] mut data:u8[4];data.[active]=true;data[0]=1;return bit_as<i32>(data);}
let1 n:i32=f();
)",
          D::err_eval_unwritten);
}

// Taking an address moves a number or a pointer of a frame to memory.
TEST(stage_scalars_of_a_frame) {
    evaluates(R"(
fn set(at:mut (mut i32*)*,to:mut i32*)->void{*at=to;}
fn change(mut n:i32)->i32{let p:mut i32* = &n;*p+=5;n*=2;return n;}
fn either(first:bool,a:mut i32*,b:mut i32*)->mut i32*{return first ? a : b;}
fn test()->i32{
    let mut a:i32=1;
    let mut b:i32=change(10);
    let mut p:mut i32* = &a;
    *p+=2;
    let q:mut (mut i32*)* = &p;
    set(q,&b);
    *p+=a;
    **q+=3;
    p=either(p!=&b,q==&p ? &b : &a,&a);
    *p*=2;
    return a+b;
}
)",
              42);
}

// An assignment through a base pointer keeps the type of the object.
TEST(stage_base_assignment) {
    evaluates(R"(
struct [virtual] Base {
    let mut n:i32;
    fn init(&mut self,n:i32):n=n{}
    fn [virtual] id(&self)->i32{return self.n;}
}
struct Derived:Base {
    fn init(&mut self):Base(1){}
    fn [override] id(&self)->i32{return self.n*6;}
}
fn set(p:mut Base*)->void{*p=Base(7);}
fn id(p:Base*)->i32{return p->id();}
fn test()->i32{let mut d:Derived;set(&d);return id(&d);}
)",
              42);
}

TEST(stage_union_keys_and_inspection) {
    auto s = expand(R"(
union Key {let mut a:i32;let mut b:i32;}
fn key(first:bool)->Key{
    let mut k:Key;
    if(first){k.a=3;}else{k.b=3;}
    return k;
}
let slot<K:Key>{let mut slot:i32=1;}
let1 current:Key=key(true);
fn main()->i32{
    slot<current> = 41;
    return slot<key(false)>+slot<key(true)>-42;
}
)");
    auto text = success(s);
    CHECK(s.globals().size() == 1);
    auto current = s.globals()[0];
    CHECK(current.child(0)->value == "3");
    CHECK(current.child(1)->kind == CompilerVariable::Kind::Inactive);
    test::Program app(OptimizationLevel::O0);
    app.source(text);
    app.compile();
    CHECK(app.run().empty());
    error(R"(
struct Key {let [noinit] mut n:i32;fn init(&mut self){}}
fn v<K:Key>()->i32{return 1;}
fn f()->i32{return v<Key()>();}
)",
          D::err_binder);
}

TEST(stage_pointer_arithmetic) {
    evaluates(R"(
fn test()->i32{
    let x:i32[3]=[1,2,3];
    let p:i32* = &x[0];
    let q:i32* = &x[3];
    return p<q && q-p==3 && p-q == -3?42:0;
})",
              42);
    error("fn f()->isize{let a:i32=1;let b:i32=2;return &b - &a;}let1 n:isize=f();",
          D::err_eval_address);
    error(R"(
struct [base] B {let mut x:i32;}
struct D:B {let mut y:i32;}
fn f()->i32{let mut data:D[2];let p:B* = &data[0];return p[1].x;}
let1 n:i32=f();
)",
          D::err_eval_base_stride);
}

// A captured call waits for the body that receives it. The compiler runs its
// own version, and only a call that stays in the program prints a function.
TEST(stage_captured_calls) {
    const std::string tools = R"(
let1 four:i32=4;
fn twice<N:i32>()->i32{return N*2;}
fn known<>()->i32{if(meta::for_program()){return 1;}return 2;}
fn less<T:auto>(a:T,b:T)->bool{return a<b;}
fn pick(f:fn(i32,i32)->bool,a:i32,b:i32)->i32{return f(a,b)?a:b;}
fn1 up(body:meta::Block,end:i32){return meta::local{for(let mut k:i32=0;k<$end;k+=1){$body}};}
fn1 add(to:i32,what:i32){return meta::local{$to+=$what;};}
fn1 both(code:meta::Code){return meta::local{$code $code};}
fn1 check(ok:bool){return meta::local{if1(!$ok){@meta::error("no");}};}
fn1 later(name:meta::Name,what:i32){return meta::local{let $name:meta::Code=meta::local{n+=$what;};};}
fn1 none(what:i32){return meta::local{};}
)";
    for (auto &[body, n] : {
             std::pair{"#up(twice<3>()):{n+=1;}", 6},
             std::pair{"#add(n,twice<four>()+twice<1>());", 10},
             std::pair{"#both(#add(n,twice<5>()));", 20},
             std::pair{"for1(let1 mut i:i32=0;i<3;i+=1){#add(n,i+twice<i>());}", 9},
             std::pair{"#add(n,known());", 2},
             std::pair{"#add(n,pick(less<i32>,7,9));", 7},
             std::pair{"#check(twice<3>()==6);", 0},
         }) {
        auto run = std::string("{let mut n:i32=0;") + body;
        evaluates(tools + "fn test<>()->i32" + run + "return n;}", n);
        auto printed = success(
            expand(tools + "fn1 make()" + run + "return meta::local{let made:i32=$n;};}#make();"));
        CHECK(printed.find("let made: i32 = " + std::to_string(n) + ";") != printed.npos);
    }
    auto count = [](const std::string &text, std::string_view part) {
        int n = 0;
        for (size_t at = 0; (at = text.find(part, at)) != text.npos; at += part.size())
            ++n;
        return n;
    };
    // The same operands in a program, also by way of code that the compiler keeps.
    auto program = [&](std::string body) {
        return success(expand(tools +
                              "fn1 outer(){#later(.part,known());#later(.other,twice<1>());"
                              "return meta::local{$part $part};}fn run()->i32{let mut n:i32=0;" +
                              body + "return n;}"));
    };
    for (auto body : {"#add(n,known());#add(n,known());", "#outer();"}) {
        auto printed = program(body);
        CHECK(count(printed, "if (true)") == 1 && count(printed, "if (false)") == 0);
        CHECK(count(printed, "n += __huc_known_") == 2 && count(printed, "__huc_twice_") == 0);
    }
    for (auto body : {"#none(known());", "#check(known()==2);"})
        CHECK(count(program(body), "__huc_known_") == 0);
}

TEST(stage_substitution_token_boundaries) {
    run(R"(
fn id<T:auto>(v:T)->T{let temp:T=v;return temp;}
let1 n:i32=-1;
fn main()->i32{
    let value:i32=40;
    return *id<i32*>(&value)-n-@(-1)-42;
})");
}

TEST(stage_repeated_preparation_limits) {
    // A cached preparation can itself call a cached function. At the limit
    // the innermost call must still count, including calls from a builder.
    const std::string helpers = R"(
fn one<>()->i32{return 1;}
fn two<>()->i32{return @one<>();}
fn three<>()->i32{return @two<>();}
fn down<>(n:i32)->i32{if(n==0){return three();}return down(n-1);}
let first:i32=@one<>();
let warm:i32=@two<>();
let again:i32=@three<>();
)";
    success(expand(helpers + "let ok:i32=@down(508);"));
    error(helpers + "let bad:i32=@down(509);", D::err_eval_call_depth);
    error(R"(
fn1 empty(){return meta::local{};}
fn down<>(n:i32)->i32{#empty();if(n==0){return 1;}return down(n-1);}
let bad:i32=@down(511);
)",
          D::err_eval_call_depth);

    Huc1ExpandRequest request;
    request.root = "sample.huc1";
    request.overlays[request.root] = R"(module sample;
fn1 bump(n:i32){return meta::local{$n+1;$n+=1;};}
fn add<>(n:i32)->i32{let mut x:i32=n;#bump(x);return x;}
fn sum<>()->i32{return add(1)+add(2)+add(3);}
let result:i32=@sum();
)";
    uint64_t steps = 0;
    unsigned calls = 0;
    request.observe = [&](const StageStop &s) {
        steps = std::max(steps, s.state.instructions);
        if (s.kind == StageStop::Kind::Enter && !s.frames.empty() &&
            s.frames.back().kind == CompilerFrame::Kind::Evaluation &&
            s.frames.back().name.find("add") != std::string::npos)
            ++calls;
    };
    auto watched = huc1_expand(request);
    CHECK(calls == 3);
    request.observe = {};
    request.limits.instructions = steps;
    auto plain = huc1_expand(request);
    CHECK(success(plain) == success(watched));
    CHECK(plain.diagnostics().size() == 1);
    CHECK(plain.diagnostics().front().id == D::warn_discarded_value);
    CHECK(watched.diagnostics().size() == plain.diagnostics().size());
    --request.limits.instructions;
    auto result = huc1_expand(request);
    CHECK(!result.succeeded() && result.diagnostics().back().id == D::err_eval_limit);
}

// A prepared body serves many calls, also with inserted code. It is prepared
// again when a builder reads or changes a variable of the compiler.
TEST(stage_inserted_code_in_many_calls) {
    const std::string tools = R"(
fn1 up(body:meta::Block,i:meta::Name,end:i32){
return meta::local{for(let mut $i:i32=0;$i<$end;$i+=1){$body}};}
fn sum<>(n:i32)->i32{let mut s:i32=0;#up(.k,n):{s+=k;}return s;}
let1 mut calls:i32=0;
fn1 count(to:i32){calls+=1;let now:i32=calls;return meta::local{$to+=$now;};}
fn counted<>(n:i32)->i32{let mut s:i32=n;#count(s);return s;}
)";
    evaluates(tools + "fn test<>()->i32{return sum(3)+sum(5)*100+sum(0)+sum(4)*10000;}", 61003);
    evaluates(tools + "fn test<>()->i32{return counted(10)+counted(10)*100+counted(10)*10000;}",
              131211);
    // The message shows the call that fails, and not the first one.
    auto result = expand(tools + R"(fn check<>(n:i32)->i32{let mut s:i32=0;
#up(.k,n):{if(k>3){meta::error("large");}s+=1;}return s;}
let a:i32=@check(2);
let b:i32=@check(9);
)");
    CHECK(!result.succeeded() && result.diagnostics().back().id == D::err_user);
    std::set<uint32_t> lines;
    for (auto &note : result.diagnostics().back().notes)
        if (note.span)
            lines.insert(result.sources()[note.span.file].locate(note.span.begin).line);
    auto &d = result.diagnostics().back();
    auto last = result.sources()[d.span.file].locate(d.span.begin).line + 2;
    CHECK(lines.contains(last) && !lines.contains(last - 1));
}
} // namespace

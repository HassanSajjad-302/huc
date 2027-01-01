#include "support/Staging.h"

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

TEST(stage_result_handover) {
    evaluates(resource + R"(
fn make(out:mut i32*)->Resource{
    let [result] mut r:Resource=Resource(21);
    *out=read(&r.n);
    return r;
}
fn test()->i32{let mut n:i32=0;let r:Resource=make(&n);return n+r.n;}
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
} // namespace

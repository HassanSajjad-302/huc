#include "support/Fixture.h"

namespace {
using namespace huc;
using test::Fixture;

TEST(closed_enums) {
    Fixture("enum E:u8{a=1,b=3,c=E::a,d=E::c,e,f=E::d+1,}").valid();
    Fixture("enum E:c8{a='a', b=E::a+1}").valid();
    Fixture("enum E:bool{a}").expect(D::err_object_type);
    Fixture("enum E:u8{a='a'}").expect(D::err_type_mismatch);
    Fixture("enum E:u8{a,b=a}").expect(D::err_expected);
    Fixture("enum E:u8{a=E::a}").expect(D::err_unknown_member);
    Fixture("enum E:u8{a=E::b,b}").expect(D::err_unknown_member);
    Fixture("enum E:u8{a} enum F:u8{a=E::a}").expect(D::err_type_mismatch);
    Fixture("enum E:u8{a,a}").expect(D::err_duplicate_name);
    Fixture("enum E:u8{a} impl E{fn a()->void{}}").expect(D::err_duplicate_name);
    for (auto bad : {"a=1,b=0x01", "a,b=E::a+0"})
        Fixture("enum E:u8{" + std::string(bad) + "}").expect(D::err_enum_value);
    for (auto bad : {"a=255,b", "a=255,b=E::a+1", "a,b=255,c=E::a,d", "a,b=E::a-1"})
        Fixture("enum E:u8{" + std::string(bad) + "}").expect(D::err_literal_range);
    Fixture("enum E:u64{max=0xffffffffffffffffu64,overflow}").expect(D::err_literal_range);
    Fixture("enum E:u8{a} impl E{fn drop(&mut self)->void{}}").expect(D::err_impl_member);
    Fixture("enum E:u8{a} impl E{fn [virtual] f(&self)->void{}}").expect(D::err_impl_member);
}
TEST(enum_collision_hints) {
    Fixture implicit("enum E:u8{a=1,b=0,c}");
    implicit.expect(D::err_enum_value);
    auto &msg = implicit.diags.all().front();
    CHECK(implicit.sources.text(msg.span) == "c");
    CHECK(msg.detail == "assign an unused value to 'c'");
    CHECK(implicit.sources.text(msg.notes.at(0).span) == "a");

    Fixture repeated("enum E:u8{a=1,b=1}");
    repeated.expect(D::err_enum_value);
    auto &alias = repeated.diags.all().front();
    CHECK(repeated.sources.text(alias.span) == "1");
    CHECK(alias.detail == "write b = E::a for an alias");
    CHECK(repeated.sources.text(alias.notes.at(0).span) == "a");
}
TEST(enum_cases_and_casts) {
    std::string e = "enum E:u8{a,b,x=E::a} enum F:u8{a}";
    Fixture(e + "fn f(v:E)->void{switch(v){case E::x,E::b{}}}").valid();
    Fixture(e + "fn f(v:E)->void{switch(v){case E::a{}case E::x{}else{}}}")
        .expect(D::err_duplicate_case);
    Fixture(e + "fn f(v:E)->void{switch(v){case F::a{}else{}}}").expect(D::err_case_value);
    Fixture(e + "fn f(v:E)->void{switch(v){case 0{}else{}}}").expect(D::err_case_value);
    Fixture missing(e + "fn f(v:E)->void{switch(v){case E::b{}}}");
    missing.expect(D::err_switch_coverage);
    CHECK(missing.messages().find("E::a") != std::string::npos);
    Fixture(e + "fn f()->E{return enum_as<E>(0);}").expect(D::err_type_mismatch);
    Fixture(e + "fn f()->E{return enum_as<E>(old 1u8,);}").valid();
    Fixture(e + "fn f()->E{return true ? E::a : enum_as<E>(2u8);}").expect(D::err_enum_member);
    Fixture(e + "fn f()->E{return as<E>(1u8);}").expect(D::err_cast);
    Fixture(e + "fn f(v:E)->i32{return as<i32>(v);}").expect(D::err_cast);
    Fixture(e + "fn f(v:E)->u8{return v;}").expect(D::err_type_mismatch);
    Fixture(e + "fn f(v:E)->bool{return v==F::a;}").expect(D::err_type_mismatch);
    Fixture(e + "fn f(v:E)->void{if(v){}}").expect(D::err_condition);
    Fixture(e + "fn f(v:E)->void{v+1;}").expect(D::err_operator);
    Fixture(e + "fn [callconv(c)] f(n:E)->void{}").expect(D::err_c_signature);
    Fixture(e + "type T=E; type P=fn [callconv(c)](T*)->void;").expect(D::err_c_signature);
    Fixture(e + R"(extern "C" { void g(int, ...); } fn f()->void{c::g(0,E::a);})")
        .expect(D::err_c_variadic);
}
TEST(enum_default) {
    std::string e = "enum E:u8{a=1}";
    for (auto bad : {"let mut e:E;", "let mut array:E[4];", "fn f()->void{let mut e:E;}",
                     "struct S{let mut e:E;fn [fieldwise] init(&mut self);}"})
        Fixture(e + bad).expect(D::err_missing_init);
    Fixture(e + "union U { let mut e:E; } let mut u:U; let [noinit] mut v:E;").valid();
}
TEST(union_rules) {
    Fixture("union U; union U { let mut next:U*; };").valid();
    Fixture("union U; struct U{}").expect(D::err_forward_mismatch);
    Fixture("struct U; union U{let mut x:i32;}").expect(D::err_forward_mismatch);
    Fixture("union U{let mut x:U;}").expect(D::err_recursive_layout);
    Fixture("union U{let mut x:U[2];}").expect(D::err_recursive_layout);
    Fixture("union U; let mut x:U;").expect(D::err_incomplete_type);
    Fixture("union U; pub union U{let mut n:u32;}").expect(D::err_forward_mismatch);
    Fixture("union [align(1)] U{let mut x:i64;}").expect(D::err_alignment);
    Fixture("union U{let mut x:u64[144115188075855872];}").expect(D::err_layout_size);
    Fixture("union U{let mut x:i32; let mut x:i8;}").expect(D::err_duplicate_name);
    for (auto bad : {"", "let n:i32;", "let mut n:i32=0;", "let [noinit] mut n:i32;"})
        Fixture("union U{" + std::string(bad) + "}").expect(D::err_expected);
    Fixture("union [pack(1)] U{let mut x:i32;}").expect(D::err_attribute_target);
    Fixture("union [align(8)] U;").expect(D::err_forward_attribute);
    Fixture("union U{let mut x:i32;} impl U{fn read(&self)->i32{return 0;}}")
        .expect(D::err_impl_target);
    Fixture("union U{let mut x:i32;} type P=U*;fn [callconv(c)] bad(x:P)->void{}")
        .expect(D::err_c_signature);
    Fixture("union U{let mut x:i32;} fn f()->void{let [noinit] mut u:U; u.x=1;}")
        .expect(D::err_inactive_root);
    Fixture("union U{let mut x:i32;} fn f()->void{let mut u:U; u.x.[active]=true;}")
        .expect(D::err_active_target);
    Fixture("union [align(8)] U{let mut x:i32;}struct [pack(1)] P{let mut u:U[2];}")
        .expect(D::err_pack_alignment);
    Fixture("union U{let mut x:i32;}struct [pack(1)] P{let tag:u8;let mut u:U;}"
            "fn f(p:P*)->i32*{return &p->u.x;}")
        .expect(D::err_packed_field);
}
TEST(packed_union_owner) {
    std::string decls = R"(
struct Owner {
    let mut data:i64[4];
    fn [fieldwise] init(&mut self);
    fn [fieldwise] copy(&self)->Owner;
    fn drop(&mut self)->void{}
}
union Slot { let mut owner:Owner; let mut code:i32; }
struct [pack(1)] Packed { let tag:u8; let mut slot:Slot; }
fn make()->Owner{return Owner();}
fn f(p:mut Packed*)->void{
)";
    for (auto expr : {"p->slot.owner=make();", "let x:Owner=take p->slot.owner;",
                      "let x:Owner=copy p->slot.owner;", "init_at(&p->slot.owner,make());"})
        Fixture(decls + expr + "}").expect(D::err_packed_field);
    Fixture(decls + "p->slot.code=42;let n:usize=offset_of<Packed>(.slot.owner);}").valid();
}
TEST(bit_as_types) {
    Fixture("fn f()->u32{return bit_as<u32>(1.0);}").expect(D::err_bit_as_size);
    Fixture("fn f()->u32{return bit_as<u32>();}").expect(D::err_intrinsic_arguments);
    Fixture("fn f()->u32{return bit_as<u32>(1,2);}").expect(D::err_intrinsic_arguments);
    Fixture("fn bit_as()->void{}").expect(D::err_intrinsic_name);
    Fixture("fn f()->void{bit_as;}").expect(D::err_intrinsic_name);
    for (auto ty : {"bool", "bool[4]", "i32*", "fn()->void", "E", "S", "U", "S[2]"}) {
        std::string defs = "enum E:u8{x} struct S{let n:i32;} union U{let mut x:i32;}";
        Fixture(defs + "fn f(x:" + ty + ")->void{bit_as<u32>(x);}").expect(D::err_object_type);
        Fixture(defs + "fn f()->void{bit_as<" + ty + ">(1u32);}").expect(D::err_object_type);
    }
}
TEST(offset_paths) {
    Fixture("struct P; fn f()->usize{return offset_of<P>(.x);}struct P {let x:i32;}").valid();
    Fixture("struct P; let n:usize=offset_of<P>(.x);").expect(D::err_incomplete_type);
    Fixture("let n:usize=offset_of<P>(.x);struct P{let x:i32;}").expect(D::err_unknown_name);
    Fixture("struct P {fn f(&self)->i32{return self.x;}let x:i32;}").expect(D::err_unknown_member);
    Fixture("struct P; let n:usize=offset_of<P*>(.x);").expect(D::err_object_type);
    Fixture(R"(extern "C" { struct P; } let n:usize=offset_of<c::struct_P>(.x);
             extern "C" {struct P {int x;};})")
        .expect(D::err_c_incomplete);
    std::string defs = "struct P{let [bits(3)] x:u8; let p:P*; fn f()->void{}}";
    for (auto path : {".x", ".p.x", ".f"})
        Fixture(defs + "let n:usize=offset_of<P>(" + path + ");").expect(D::err_offset_field);
    for (auto path : {"x", ".x()", ".p->x", ".p[0]", ".[active]", "old .x", ".x,.p", ""})
        Fixture(defs + "let n:usize=offset_of<P>(" + path + ");").expect(D::err_expected);
    Fixture("fn offset_of()->void{}").expect(D::err_intrinsic_name);
    Fixture missing("struct P; let n:usize=offset_of<P>(.a.b);struct P{let a:Q;} struct Q{}");
    missing.expect(D::err_unknown_name);
    Fixture deferred("struct Q{let val:u16;}struct P;let n:usize=offset_of<P>(.a.missing);"
                     "struct P{let a:Q;}");
    deferred.expect(D::err_unknown_member);
    CHECK(deferred.sources.text(deferred.diags.all().front().span) == "missing");
    Fixture(R"(extern "C" { struct Bits {unsigned int old : 3;}; }
               let n:usize=offset_of<c::struct_Bits>(.old);)")
        .expect(D::err_offset_field);
}
} // namespace

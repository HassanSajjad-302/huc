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
TEST(complete_type_at_use) {
    const std::string prefix = "struct S; type Alias=S; type F=fn(S)->S;";
    const std::string definition = "struct S{let mut x:i32; fn [fieldwise] init(&mut self);}";
    Fixture(prefix + "fn next(p:S*)->S* {return p;} fn make(x:S)->Alias;" + definition +
            "fn make(x:S)->Alias{return x;}")
        .valid();
    for (auto use : {"struct R{let [noinit] mut s:S;}",
                     "union U{let mut s:S;}",
                     "struct R{let items:S[2];}",
                     "let mut s:Alias;",
                     "fn f()->void {let [noinit] mut s:S;}",
                     "fn f(s:S)->void {}",
                     "fn f()->S {}",
                     "fn f(p:S*)->i32 {return p->x;}",
                     "fn f(p:S*)->void {*p;}",
                     "fn f(p:S*)->void {p[0];}",
                     "fn f(p:S*)->void {p+1;}",
                     "fn f(p:S*)->void {p-p;}",
                     "fn f()->void {S();}",
                     "fn f(p:mut S*)->void {drop_at(p);}",
                     "fn f(p:mut S*)->void {init_at(p,S());}",
                     "fn f(p:mut S*)->void {*p=S();}",
                     "fn f(p:mut S*)->void {copy *p;}",
                     "fn f(p:mut S*)->void {take *p;}",
                     "let n:usize=size_of<S>();",
                     "let n:usize=align_of<S>();",
                     "let n:usize=offset_of<S>(.x);"})
        Fixture(prefix + use + definition).expect(D::err_incomplete_type);
    Fixture("union U;fn get(p:U*)->i32{return p->x;}union U{let mut x:i32;}")
        .expect(D::err_incomplete_type);
    Fixture("struct S; type A=S; struct S{let field:A;}").expect(D::err_recursive_layout);
    Fixture("struct S{let field:S[2];}").expect(D::err_recursive_layout);
    for (auto use : {"(*p).x", "p[1].x", "make().x"}) {
        Fixture f(prefix + "fn make()->S; fn f(p:S*)->i32{return " + use + ";}" + definition +
                  "fn make()->S{return S();}");
        f.expect(D::err_incomplete_type);
    }
}
TEST(inline_completion) {
    Fixture(R"(
struct Part {
    fn width() -> usize { return size_of<Part>(); }
    let bytes: usize = Part::width();
    fn init(&mut self) : bytes = Part::total() { self.flag = true; }
    let mut flag: bool;
    fn total() -> usize { return align_of<Part>() + offset_of<Part>(.flag); }
})")
        .valid();
    Fixture("struct S{let n:usize=size_of<S>();}").expect(D::err_incomplete_type);
    Fixture("struct S{let n:usize=align_of<S>();}").expect(D::err_incomplete_type);
    Fixture("struct S{let n:usize=offset_of<S>(.n);}").expect(D::err_incomplete_type);
    Fixture("struct S{let n:usize=S::width(); fn width()->usize{return 0;}}")
        .expect(D::err_unknown_member);
    std::string derived = "struct [base] B{} struct D:B {fn get()->mut D* {return null;} ";
    Fixture(derived + "let p:D* = D::get(); fn base()->B* {return D::get();}}").valid();
    Fixture(derived + "let p:B* = D::get();}").expect(D::err_pointer_conversion);
    Fixture(derived + "let p:B* = as<B*>(D::get());}").expect(D::err_cast);
    Fixture("struct S{fn init(&mut self): x=1 {} let x:i32;}").expect(D::err_init_entry);
    Fixture("struct S{fn [fieldwise] init(&mut self,x:i32);let x:i32;}")
        .expect(D::err_fieldwise_parameter);
    Fixture("struct S{fn init(&mut self);let x:i32;}impl S{fn init(&mut self):x=1{}}").valid();
    Fixture("struct A{fn early(&self)->void{self.later();}}"
            "impl A{fn later(&self)->void{}}")
        .expect(D::err_unknown_member);
    Fixture("struct A{fn early(&self)->i32{return later();}} fn later()->i32{return 1;}")
        .expect(D::err_unknown_name);
}
TEST(field_types) {
    const std::string defs =
        "struct Later; struct [virtual] Shape{fn [abstract] area(&self)->i32;} ";
    for (auto [type, code] : {std::pair{"Missing", D::err_unknown_name},
                              {"void", D::err_object_type},
                              {"S", D::err_recursive_layout},
                              {"S[2]", D::err_recursive_layout},
                              {"Later", D::err_incomplete_type},
                              {"Shape", D::err_abstract_value},
                              {"u8[4611686018427387904]", D::err_layout_size}})
        Fixture(defs + "struct S{let x:" + type + ";}").expect(code);
    Fixture("struct S{let [bits(40)] x:i32;}").expect(D::err_bit_field);
}
TEST(base_types) {
    for (auto text :
         {"struct A:A::Missing {}", "struct A; type Alias=A; struct A:Alias::Missing {}"}) {
        Fixture f(text);
        f.expect(D::err_unknown_member);
        CHECK(f.sources.text(f.diags.all().front().span) == "Missing");
    }
    for (auto base : {"struct B {let m:i32;}", "struct B;", "union B {let mut m:i32;}",
                      "type B=i32;", "enum B:i32 {m}"})
        Fixture(std::string(base) + " struct S:B {}").expect(D::err_base_type);
    Fixture("struct S{fn init(&mut self):S(){}}").expect(D::err_base_entry);
    Fixture("struct [base,pack(1)] S {let x:i32;}").expect(D::err_hierarchy_attribute);
}
TEST(derived_types) {
    const std::string defs = "struct [virtual] B {} struct [base] S:B {let mut n:i32; "
                             "fn [virtual] f(&self)->i32 {return 1;}} "
                             "struct [base] X {let x:i32;} ";
    for (auto [text, code] :
         {std::pair{"fn f(s:S*)->i32* {return s;}", D::err_pointer_conversion},
          {"union U{let mut x:i32;} fn f(s:S*)->U* {return s;}", D::err_pointer_conversion},
          {"extern \"C\" { struct R { int x; }; } fn f(s:S*)->c::struct_R* {return s;}",
           D::err_pointer_conversion},
          {"struct T:S{} fn f(s:S*)->T* {return s;}", D::err_pointer_conversion},
          {"fn f(s:S*)->mut X* {return s;}", D::err_pointer_conversion},
          {"fn f(x:X*)->S* {return as<S*>(x);}", D::err_cast},
          {"fn f(s:S*)->B {return *s;}", D::err_base_conversion},
          {"fn f(s:S*)->i32 {return *s;}", D::err_type_mismatch},
          {"struct T:S {let n:i32;}", D::err_inherited_name},
          {"struct T:S {fn f(&self)->i32 {return 1;}}", D::err_missing_override},
          {"struct T:S {fn [override] f(&self)->i64 {return 1;}}", D::err_override},
          {"struct T:S {fn [virtual] g(&self)->i32 {return 1;}}", D::err_virtual_member},
          {"struct T:S {fn [virtual] drop(&mut self)->void {}}", D::err_virtual_drop},
          {"struct [pack(1)] T:S {}", D::err_hierarchy_attribute}})
        Fixture(defs + text).expect(code);
    Fixture("struct S{fn [override] f(&self)->i32{return 1;}}").expect(D::err_virtual_member);
}
TEST(signatures_and_returns) {
    Fixture("fn f(x:void)->void{}").expect(D::err_object_type);
    Fixture("fn f()->i32{return;}").expect(D::err_return);
    Fixture("type Slot=fn [virtual] (i32[2])->i32;").expect(D::err_function_type);
    Fixture("struct S {fn init(&mut self,x:i32) {} fn init(&mut self,x:i32) {}}")
        .expect(D::err_duplicate_name);
    Fixture("fn f(p:mut i32*)->void {p[0].[active]=true;}").expect(D::err_active_target);
    Fixture("let x:i32;").expect(D::err_initializer_required);
}
TEST(attribute_names) {
    for (auto text : {"struct [typo] S {}", "struct S {let [typo] x:i32;}", "fn [typo] f()->void;",
                      "type F=fn [typo] ()->void;", "let [typo] x:i32=1;"})
        Fixture(text).expect(D::err_unknown_attribute);
    for (auto bad : {"callconv", "callconv()", "callconv(typo)", "callconv(c,c)"})
        Fixture("fn [" + std::string(bad) + "] f()->void {}").expect(D::err_attribute_argument);
    Fixture("fn f(x:i32)->i32 {return x;} let p:fn [callconv(c)](i32)->i32 = f;")
        .expect(D::err_c_callback);
}
TEST(padding_diagnostics) {
    for (auto bits : {"bits", "bits()", "bits(bad)", "bits(3,4)"})
        Fixture("struct S{let [" + std::string(bits) + "] _:u32;}")
            .expect(D::err_attribute_argument);
    Fixture("struct S{let [bits(300u8)] _:u32;}").expect(D::err_literal_range);
    Fixture("struct S{let _:u32;}").expect(D::err_reserved_name);
    Fixture("struct S{let [bits(0)] _:u32;}").expect(D::err_bit_field);
    Fixture("struct [align(8)] S{let [bits(0)] _:u16;let [bits(0)] _:u32;}")
        .expect(D::err_bit_field);
    Fixture("struct S{let [bits(0)] _:u32;let x:u8;}").valid();
    Fixture("struct [virtual] S{let [bits(0)] _:u32;}").valid();
}
TEST(abstract_function_signatures) {
    std::string defs = "struct A; type Before=fn(A)->void; "
                       "struct [virtual] A{fn [abstract] size(&self)->i32; "
                       "fn [fieldwise] copy(&self)->A;} type After=fn(A)->void;";
    Fixture(defs + "fn convert(f:Before)->After{return f;}").valid();
    Fixture(defs + "fn bad(x:A)->void{}").expect(D::err_abstract_value);
    Fixture call(defs + "fn bad(f:Before,p:A*)->void{f(*p);}");
    call.expect(D::err_abstract_value);
    Fixture(defs + "fn bad(f:fn()->A)->void{f();}").expect(D::err_abstract_value);
}
TEST(impl_forwards) {
    Fixture("struct T{} impl T{fn [fieldwise] init(&mut self);}").expect(D::err_fieldwise_form);
    Fixture("struct T{} impl T{fn a(&self)->i32; fn b(&self)->i32{return self.a();}}"
            "impl T{fn a(&self)->i32{return 1;}}")
        .valid();
    Fixture("enum E:u8{x} impl E{fn a()->i32; fn b()->i32{return E::a();}"
            "fn a()->i32{return 1;}}")
        .valid();
    Fixture("impl T{}").expect(D::err_impl_target);
    Fixture("struct T{} impl T{fn f()->void;}").expect(D::err_missing_definition);
    Fixture("struct T{fn f()->void;} impl T{fn f()->void;}").expect(D::err_duplicate_name);
    Fixture("struct T{} impl T{fn f()->void;} impl T{fn f()->void;}").expect(D::err_duplicate_name);
    for (auto body : {"fn f(&mut self,x:i32)->i32{return x;}", "fn f(&self,x:i64)->i32{return 0;}",
                      "fn f(&self,x:i32)->i64{return x;}"})
        Fixture("struct T{} impl T{fn f(&self,x:i32)->i32;" + std::string(body) + "}")
            .expect(D::err_forward_mismatch);
    for (auto member : {"fn init(&mut self);", "fn drop(&mut self)->void;", "fn copy(&self)->T;",
                        "fn [virtual] f(&self)->void;", "fn [override] f(&self)->void;"})
        Fixture("struct T{} impl T{" + std::string(member) + "}").expect(D::err_impl_member);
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
    Fixture("struct P; fn f()->usize{return offset_of<P>(.x);}struct P {let x:i32;}")
        .expect(D::err_incomplete_type);
    Fixture("struct P; let n:usize=offset_of<P>(.x);").expect(D::err_incomplete_type);
    Fixture("let n:usize=offset_of<P>(.x);struct P{let x:i32;}").expect(D::err_unknown_name);
    Fixture("struct P {fn f(&self)->i32{return self.x;}let x:i32;}").valid();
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
    Fixture missing("struct P{let a:Q;} struct Q{}");
    missing.expect(D::err_unknown_name);
    Fixture invalid("struct Q{let val:u16;} struct P{let a:Q;} "
                    "let n:usize=offset_of<P>(.a.missing);");
    invalid.expect(D::err_unknown_member);
    CHECK(invalid.sources.text(invalid.diags.all().front().span) == "missing");
    Fixture(R"(extern "C" { struct Bits {unsigned int old : 3;}; }
               let n:usize=offset_of<c::struct_Bits>(.old);)")
        .expect(D::err_offset_field);
}
} // namespace

#include "support/Fixture.h"

namespace {
using namespace huc;
using test::Fixture;

TEST(labels_and_jumps) {
    Fixture(R"(extern "C" { int label(void); }
fn test(n:i32)->void {
    let done: i32 = 0;
    if (n == done) { goto done; }
    { label a: let x: i32 = 0; }
    { label a: c::label(); }
    label done: {}
})")
        .valid();
    for (auto bad : {"label label_name: label label_name: {}", "label one: label two: return;"}) {
        Fixture f("fn test()->void{" + std::string(bad) + "}");
        f.expect(D::err_multiple_labels);
        CHECK(f.diags.error_count() == 1);
        CHECK(f.diags.all().front().notes.at(0).id == D::note_declaration);
    }
    for (auto bad : {"label x:{} { label x:{} }", "{ label x:{} } label x:{}"})
        Fixture("fn test()->void{" + std::string(bad) + "}").expect(D::err_label_shadow);
    for (auto bad :
         {"{label x: {}} goto x;", "goto x; {label x: {}}", "let x:i32=1; goto x;",
          "while(true){continue x;}", "switch(true){case true{goto x;} else{label x:{}}}"})
        Fixture("fn test()->void{" + std::string(bad) + "}").expect(D::err_unknown_label);
    for (auto bad : {"label x: {} break x;", "label x: { for(;;){continue x;} }",
                     "break x; label x: while(true){}", "label x:for(;;){} continue x;"}) {
        Fixture f("fn test()->void{" + std::string(bad) + "}");
        f.expect(D::err_loop_target);
        CHECK(f.diags.error_count() == 1);
        CHECK(f.diags.all().front().notes.at(0).id == D::note_declaration);
    }
    Fixture("fn f()->void{label a:{} label a:{}}").expect(D::err_duplicate_name);
    Fixture("fn f()->void{label _: {}}").expect(D::err_reserved_name);
    Fixture("fn f()->void{label done;}").expect(D::err_expected);
    Fixture("fn f()->void{label done:}").expect(D::err_expected);
    Fixture("fn f()->void{retry: client::open();}").expect(D::err_expected);
    Fixture("fn f()->void{x: i32 = 1;}").expect(D::err_binding_syntax);
    Fixture("fn f()->void{for(;;){break label rows;}}").expect(D::err_expected);
    Fixture("fn f()->void{for(;;){continue label rows;}}").expect(D::err_expected);
    Fixture("fn f()->never{label again: goto again;}").valid();
}
TEST(jump_scope_and_lifetime) {
    for (auto binding : {"let x:i32=0;", "let [noinit] x:i32;", "let [noinit,result] x:i32;"}) {
        Fixture f("fn f(n:bool)->i32{if(n){let x:i32=3;goto done;}" + std::string(binding) +
                  "label done:for(;;){}}");
        f.expect(D::err_jump_binding);
        auto &msg = f.diags.all().front();
        CHECK(msg.notes.size() == 2);
        CHECK(f.sources.text(msg.span) == "done");
        CHECK(f.sources.text(msg.notes[0].span) == "x");
    }
    std::string defs = "struct [nocopy] S{fn [fieldwise] init(&mut self);} fn consume(x:S)->void{}";
    Fixture cycle(defs + "fn work(mut s:S)->never{label again: consume(s); goto again;}");
    cycle.expect(D::err_inactive_root);
    auto &notes = cycle.diags.all().front().notes;
    CHECK(notes.at(0).id == D::note_moved);
    Fixture(defs + "fn work(mut s:S)->never{label again: consume(s); s=S(); goto again;}").valid();
    Fixture(defs +
            "fn f(mut s:S,c:bool)->void{switch(c){case true{consume(s);}case false{}} consume(s);}")
        .expect(D::err_inactive_root);
    Fixture(
        defs +
        "fn f(mut s:S)->void{switch(true){case true{}case false{}else{consume(s);}} consume(s);}")
        .expect(D::err_inactive_root);
    Fixture(
        defs +
        "fn f(mut s:S,c:bool)->void{switch(c){case true{consume(s);return;}else{}} consume(s);}")
        .valid();
    Fixture(
        "fn f(b:bool)->i32{let [noinit,result] n:i32;switch(b){case false{n=1;}else{}} return n;}")
        .expect(D::err_inactive_root);
}
TEST(switch_grammar) {
    for (auto bad : {"{}", "{else{}}", "{case {}}", "{case 1: {}}", "{case 1,2,,{}}",
                     "{case 1{} else{} case 2{}}", "{case 1{} else{} else{}}", "{case 1+2{}}",
                     "{case bit_as<u32>(1.0f32){}else{}}", "{case offset_of<T>(.x){}else{}}",
                     "{case 1{} label here: case 2{}}"})
        Fixture("fn work(x:i32)->void{switch(x)" + std::string(bad) + "}").expect(D::err_expected);
    Fixture("fn f(x:i32)->void{switch [likely](x){case 1{}else{}}}")
        .expect(D::err_attribute_target);
    Fixture("fn f(x:u32)->void{switch(x){case [unroll(4)] 1{}else{}}}")
        .expect(D::err_attribute_target);
    Fixture("fn f()->void{switch(false){case true{break;}else{}}}").expect(D::err_loop_control);
    Fixture("fn f(x:i32*)->void{switch(x){case 0{}else{}}}").expect(D::err_object_type);
}

TEST(switch_integer_domain) {
    std::string all;
    for (int i = 0; i < 256; ++i)
        all += std::to_string(i) + ",";
    Fixture("fn f(x:u8)->i32{switch(x){case " + all + "{return 1;}}}").valid();
    Fixture("fn f(x:u64)->void{switch(x){case " + all + "18446744073709551615u64{}}}")
        .expect(D::err_switch_coverage);
    Fixture("fn f(x:i8)->void{switch(x){case -128,127{}else{}}}").valid();
    Fixture("fn f(x:i32)->void{switch(x){case -128i8{}else{}}}").expect(D::err_literal_range);
    Fixture("fn f(x:u16)->void{switch(x){case 256u8{}else{}}}").expect(D::err_literal_range);
    Fixture("fn f(x:u8)->void{switch(x){case -1{}else{}}}").expect(D::err_literal_range);
    Fixture("fn f(x:bool)->void{switch(x){case true{}}}").expect(D::err_switch_coverage);
    Fixture("fn f(x:bool)->void{switch(x){case 1{}else{}}}").expect(D::err_case_value);
    Fixture("let n:u8=1;fn f(x:u8)->void{switch(x){case n{}else{}}}").expect(D::err_case_value);
    Fixture twice("fn f(x:i32)->void{switch(x){case -1u8,255{}else{}}}");
    twice.expect(D::err_duplicate_case);
    auto &fail = twice.diags.all().front();
    CHECK(twice.sources.text(fail.span) == "255");
    CHECK(fail.notes.front().id == D::note_case);
    CHECK(twice.sources.text(fail.notes.front().span) == "-1u8");
    Fixture(R"(extern "C" { enum { x=42 }; }
        fn f(n:u8)->void{switch(n){case c::x{}case 42u64{}else{}}})")
        .expect(D::err_duplicate_case);
}
} // namespace

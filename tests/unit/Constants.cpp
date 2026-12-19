#include "support/Fixture.h"
#include "support/Programs.h"

namespace {
using namespace huc;
using test::Fixture;
constexpr const char *entry = " fn main()->i32{return 0;}";
TEST(global_data_without_entry) {
    auto src = test::read(HUC_TEST_ROOT "/tests/execute/constant-data.huc0");
    src.resize(src.find("fn main()"));
    // Force the pointers and data to remain observable to an external caller.
    src += R"(
fn [export, callconv(c)] resolve(i: usize) -> usize {
    if (i == 0) { return ptr_as<usize>(row); }
    if (i == 1) { return ptr_as<usize>(cell); }
    if (i == 2) { return ptr_as<usize>(end); }
    if (i == 3) { return ptr_as<usize>(ring[0].next); }
    return ptr_as<usize>(sentinel.next);
})";
    for (auto opt : {OptimizationLevel::O0, OptimizationLevel::O2}) {
        test::Program library(opt);
        library.request.require_entry = false;
        library.source(src);
        auto ir = test::read(*library.compile().find(ArtifactKind::IR));
        CHECK(ir.find("__huc.startup") == ir.npos);
        CHECK(ir.find("@llvm.global_ctors") == ir.npos);
        CHECK(ir.find("__huc.shutdown") == ir.npos);
        CHECK(ir.find("define") != ir.npos);
        CHECK(ir.find("@resolve(") != ir.npos);
    }
}
TEST(global_startup_boundaries) {
    std::string defs = R"(
struct Entry { let mut value: u32; fn [fieldwise] init(&mut self); }
let mut x:u32;
let mut y:u32;
let mut table:Entry[3];
let row:mut Entry* = &table[1];
let i:usize=1;
extern "C" { static _Thread_local int count; }
)";
    for (auto decl :
         {"let page:usize=ptr_as<usize>(&x)>>12;",
          "let mixed:usize=ptr_as<usize>(&x)^ptr_as<usize>(&y);",
          "let narrow:u32=as<u32>(ptr_as<usize>(&x));",
          "let raw:u8[8]=bit_as<u8[8]>(ptr_as<usize>(&x));", "let adjacent:bool=(&x+1)==&y;",
          "let field:mut u32* = &row->value;", "let cell:mut u32* = &table[i].value;",
          "let value:u64=bit_as<u64>(i);", "let ptr:mut i32* = &c::count;"}) {
        Fixture f(defs + decl);
        f.expect(D::err_global_startup);
        CHECK(f.diags.error_count() == 1);
        Fixture(defs + decl + entry).valid();
    }
    Fixture("let n:i32=n;").expect(D::err_global_self_read);
    Fixture(R"(
struct Node { let next:mut Node*; fn [fieldwise] init(&mut self, next:mut Node*); }
fn which()->usize{return 1;}
let mut ns:Node[2]=[Node(&ns[which()]),Node(&ns[0])];
fn main()->i32{return 0;}
)")
        .expect(D::err_global_self_read);
    Fixture("let n:i32=1+later;let later:i32=0;").expect(D::err_unknown_name);
    Fixture("let n:i32=true?0:later;let later:i32=0;").expect(D::err_unknown_name);
    Fixture("let n:i32=true?0:1/0;").expect(D::err_literal_division);
    Fixture("let n:u32=true?0:1u32<<32;").expect(D::err_literal_shift);
    Fixture("let x:i32=1;let q:mut i32* = &x;").expect(D::err_pointer_conversion);
}
TEST(runtime_global_choices) {
    std::string defs = R"(
fn next()->i32{return 1;}
let mut x:i32;
let mut y:i32;
let mut a:i32[3];
)";
    for (auto order :
         {"[next(),2147483647i32+1i32,1i32/0i32]", "[2147483647i32+1i32,next(),1i32/0i32]",
          "[2147483647i32+1i32,1i32/0i32,next()]"}) {
        auto decl = defs + "let v:i32[3]=" + order + ";";
        Fixture(decl).expect(D::err_global_startup);
        Fixture f(decl + entry);
        f.valid();
        CHECK(f.diags.all().size() == 2);
        for (auto &msg : f.diags.all())
            CHECK(msg.id == D::warn_startup_undefined);
        CHECK(f.sources.text(f.diags.all()[0].span) == "+");
        CHECK(f.sources.text(f.diags.all()[1].span) == "/");
    }
    for (auto tail : {"", entry}) {
        auto invalid = defs + "let v:i32=(1i32/0i32 == 0)?next():42;" + tail;
        Fixture f(invalid);
        f.expect(D::err_constant_operation);
        CHECK(f.diags.all().size() == 1);
        CHECK(f.sources.text(f.diags.all()[0].span) == "/");
    }
    AnalysisRequest req{.root = "warning.huc0"};
    req.overlays[req.root] = "module warning; " + defs + "let v:i32[2]=[next(),1i32/0i32];";
    req.warnings.as_errors = true;
    Fixture strict(req);
    strict.expect(D::warn_startup_undefined);
    strict.expect(D::err_global_startup);
    req.warnings.overrides["warn-startup-undefined"] = false;
    Fixture quiet(req);
    quiet.expect(D::err_global_startup);
    CHECK(quiet.diags.all().size() == 1);
    Fixture f(defs + "let v:i32=next()==1?42:1i32/0i32;" + entry);
    f.valid();
    CHECK(f.diags.all().empty());
}
TEST(symbolic_integer_addresses) {
    std::string objects = "let mut x:i32;let mut y:i32;";
    Fixture(objects + "let distinct:bool=ptr_as<usize>(&x)!=ptr_as<usize>(&y);"
                      "let nonzero:bool=ptr_as<usize>(&x)!=0;")
        .valid();
    Fixture(objects + "let adjacent:bool=ptr_as<usize>(&x+1)==ptr_as<usize>(&y);")
        .expect(D::err_global_startup);
    Fixture(objects + "let order:bool=ptr_as<usize>(&x)<ptr_as<usize>(&y);")
        .expect(D::err_global_startup);
    Fixture(objects + "let invalid:i32* = ptr_as<i32*>(ptr_as<usize>(&x)+8usize)-1;")
        .expect(D::err_constant_operation);
}
TEST(global_string_addresses) {
    Fixture(R"(
let same: bool = &"abc"[1] == &"a" "bc"[1];
let different: bool = &"abc"[0] != &"abc"[1];
let present: bool = "abc" != null;
let skipped: bool = true || &"abc"[1] == "bc";
)")
        .valid();
    for (auto expr :
         {R"(&"abc"[1] == &"bc"[0])", R"("bc" != "abc" + 1)",
          R"(ptr_as<usize>("abc") + 1usize == ptr_as<usize>("bc"))", R"("left" != "right")"}) {
        Fixture f("let result: bool = " + std::string(expr) + ";");
        f.expect(D::err_global_startup);
        CHECK(f.diags.error_count() == 1);
        auto op = f.sources.text(f.diags.all().front().span);
        CHECK(op == "==" || op == "!=");
    }
}
TEST(linked_string_addresses) {
    for (auto level : {OptimizationLevel::O0, OptimizationLevel::O2}) {
        test::Program p(level);
        p.source(R"(module strings;
let tail: bool = &"abc"[1] == &"bc"[0];
let separate: bool = "bc" != "abc" + 1;
let selected: i32 = ptr_as<usize>("abc") + 1usize == ptr_as<usize>("bc") ? 1 : 2;
fn [noinline] equal(a: c8*, b: c8*) -> bool { return a == b; }
fn main() -> i32 {
    let actual: bool = equal(&"abc"[1], "bc");
    if (tail != actual || separate == actual) { return 1; }
    if (selected != (actual ? 1 : 2)) { return 2; }
    return 0;
}
)");
        p.compile();
        // Reuse the same object. LLD can merge suffixes at -O2.
        CHECK(p.run().empty());
        p.options.libraries.push_back("-Wl,-O2");
        CHECK(p.run().empty());
    }
}
TEST(global_address_bitfield) {
    Fixture(R"(
let mut x: i32;
struct Half {
    let [bits(32)] address: usize;
    fn [fieldwise] init(&mut self, address: usize);
}
let h: Half = Half(ptr_as<usize>(&x));
)")
        .expect(D::err_global_startup);
}
TEST(global_pointer_projections) {
    std::string defs = "let [align(8)] mut data:u8[16];";
    Fixture(defs + "let raw:i64* = ptr_as<i64*>(&data[1]);").valid();
    Fixture(defs + "let ok:i64* = &*ptr_as<i64*>(&data[8]);").valid();
    Fixture(defs + "let bad:i64* = &*ptr_as<i64*>(&data[1]);").expect(D::err_constant_operation);
    Fixture(defs + "let bad:i64* = &ptr_as<i64*>(&data[1])[0];").expect(D::err_constant_operation);
    Fixture(defs + "let bad:i64* = &*ptr_as<i64*>(&data[16]);").expect(D::err_constant_operation);
    Fixture(defs + "let bad:i64* = &*as<i64*>(null);").expect(D::err_constant_operation);
}
TEST(global_numeric_conversions) {
    for (auto n : {"1e200f32", "0x1.ffffffp127f32", "1e400f64"})
        Fixture("let n:f64=" + std::string(n) + ";").expect(D::err_literal_range);
    Fixture("let n:f32=0.1f64;").expect(D::err_type_mismatch);
    Fixture("let n:f32=1e200;").expect(D::err_literal_range);
    Fixture("let n:f64=1e400;").expect(D::err_literal_range);
    Fixture("let n:f32=0x1.fffffe8p127;").valid();
    Fixture("let n:f32=0x1.fffffep127f32*2.0f32;").valid();
    Fixture("let n:i64=as<i64>(-0x1p63);").valid();
    Fixture("let n:i64=as<i64>(0x1p63);").expect(D::err_constant_conversion);
    Fixture("let n:u64=as<u64>(0x1p64);").expect(D::err_constant_conversion);
    Fixture("let n:u8=as<u8>(-1.0);").expect(D::err_constant_conversion);
    Fixture("let n:i8=-as<i8>(128);").expect(D::err_constant_operation);
    Fixture("let n:i8=as<i8>(128)/-1i8;").expect(D::err_constant_operation);
}
} // namespace

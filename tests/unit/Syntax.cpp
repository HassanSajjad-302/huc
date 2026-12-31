#include "huc/front/Syntax.h"
#include "support/Test.h"

using namespace huc;
namespace {
struct Parsed {
    Sources src;
    Diagnostics d;
    syntax::Tree tree;
    syntax::File file;
    void parse(FileId id) { file = syntax::parse(tree, id, src, d); }
    void parse(std::string text) { parse(src.add("test.huc0", "module test;\n" + text)); }
    std::string valid() {
        std::string msg;
        for (auto &entry : d.all())
            msg += render(entry, src);
        if (d.failed())
            throw std::runtime_error(msg);
        return syntax::dump(tree, file);
    }
};
} // namespace
TEST(parser_examples) {
    // The documentation check verifies the example list by filename.
    bool found = false;
    for (auto &e : std::filesystem::directory_iterator(HUC_TEST_ROOT "/docs/huc0/examples")) {
        if (e.path().extension() != ".huc0")
            continue;
        Parsed p;
        std::string error;
        auto id = p.src.load(e.path(), error);
        CHECK(id);
        p.parse(id);
        CHECK(!p.valid().empty());
        found = true;
    }
    CHECK(found);
}
TEST(parser_c_blocks) {
    Parsed p;
    p.parse(R"(extern "C" { /* } */ char ch = '}'; char* str = "{"; // }
      int f(void) {return 7;} }
    // A HUC comment
    fn test() -> i32 { return c::f(); })");
    p.valid();
    CHECK(p.file.comments.size() == 1);
    CHECK(p.file.items.size() == 3);
    CHECK(p.src.text(p.tree.decls[p.file.items[1]].c_text).find("int f(") !=
          std::string_view::npos);
}
TEST(parser_precedence) {
    Parsed p;
    p.parse("let n: i32 = 1 + 2 * 3 << 4 & 5;");
    p.valid();
    auto &t = p.tree;
    auto &a = t.exprs[t.decls[p.file.items.back()].value];
    CHECK(a.op.text == "&");
    auto &shift = t.exprs[a.args[0]];
    CHECK(shift.op.text == "<<");
    auto &add = t.exprs[shift.args[0]];
    CHECK(add.op.text == "+");
    CHECK(t.exprs[add.args[1]].op.text == "*");
}
TEST(parser_first_error) {
    Parsed p;
    p.parse("fn good() -> void {} fn bad() -> void { let a i32; let b: i32 = ; } fn late(");
    CHECK(p.d.all().size() == 1 && p.d.all().front().id == D::err_binding_syntax);
    CHECK(p.src.text(p.d.all().front().span) == "i32");
    CHECK(p.tree.decls[p.file.items.back()].name.text == "good");
}
TEST(parser_runtime_only) {
    for (auto s : {"let1 x: i32 = 1;", "fn f<T:auto>() -> T;", "let a: auto = 1;",
                   "let a: bool = @f();", "let a: bool = is_basic<T>();",
                   "fn f() -> void { goto next(); }", "struct X { let a: u32[1+2]; }"}) {
        Parsed p;
        p.parse(s);
        CHECK(p.d.failed());
    }
}
TEST(parser_phase_names) {
    for (auto source : {"fn1 make() {}", "let fn1: i32 = 1;", "fn fn1() -> void {}"}) {
        Parsed p;
        p.parse(source);
        CHECK(p.d.failed());
        CHECK(p.src.text(p.d.all().front().span) == "fn1");
    }
    Parsed p;
    p.parse("fn is_expr_param() -> void {} fn call() -> void { c::fn1(); }");
    p.valid();
}
TEST(lexer_numbers) {
    for (auto s : {"0", "0xFf", "0_123u8", "0o721", "12_000usize", "0b10_10", "0xff00_ff00u32",
                   "0.89", "0.1f32", "0x1.8p+1", "1e1_0", "0x1f32", "0xff32", ".5f32", "1.f32",
                   "1e3f64", "1e1_0f64", "0x1.8p+1f32", "0x1p3f64"})
        CHECK(syntax::parse_number(s).valid);
    for (auto s :
         {"089", "0x_7", "0B12", "0b", "1__2", "123_", "1_i32", "1e_3", "2._3", "3_.4", "1ef32",
          "1.2.3", "12u7", "1f32", "1.0F32", "1e+f32", "0x1.8f32", "1.0_f32", "1e1_0_f64"})
        CHECK(!syntax::parse_number(s).valid);
}
TEST(parser_qualified_numbers) {
    Parsed p;
    p.parse("let x:usize=1usize+2usize-1usize; let y:f64=1e+2f64-0x1p-1f32;");
    p.valid();
    for (auto &e : p.tree.exprs)
        if (e.kind == syntax::Expr::Literal)
            CHECK(syntax::parse_number(e.op.text).valid);
}
TEST(parser_determinism) {
    auto load = []() {
        Parsed p;
        p.parse("fn f() -> i32 { let n: i32 = 9; if (n > 2) { return 1; } return 2; }");
        return p.valid();
    };
    CHECK(load() == load());
}
TEST(parser_nesting) {
    Parsed p;
    p.parse("fn f() -> i32 { return " + std::string(800, '(') + "1" + std::string(800, ')') +
            "; }");
    CHECK(p.d.failed());
    CHECK(p.d.all().front().id == D::err_nesting_limit);
}

#include "huc/common/Numbers.h"
TEST(literal_precision) {
    Integer n("123456789012345678901234567890");
    CHECK(!n.fits(64, false));
    CHECK(n.apply("*", n).apply("/", n).str() == n.str());
    CHECK(Integer("128").negate().fits(8, true));
    CHECK(!Integer("128").fits(8, true));
    CHECK(Integer("ff", 16).low_bits() == 255);
    CHECK(float_literal("0.1", true) == 0x3dcccccd);
    CHECK(float_literal("1e-50", true) == 0);
    CHECK(float_literal("0x1p-1075", false) == 0);
    CHECK(float_literal("0x1p-1074", false) == 1);
    CHECK(!float_literal("1e400", false));
    CHECK(!syntax::parse_number("0x1f32").floating);
    auto f = syntax::parse_number("0x1.8p+1f32");
    CHECK(f.floating && f.digits == "0x1.8p+1" && f.suffix == "f32");
    CHECK(float_literal("0x1.8p2", false) == 0x4018000000000000ULL);
}

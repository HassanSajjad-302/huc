#include "huc/front/Syntax.h"
#include "support/Programs.h"
#include <random>

namespace {
using namespace huc;
void analyze(std::string input) {
    AnalysisRequest request{.root = "partial.huc0",
                            .overlays = {{"partial.huc0", std::move(input)}}};
    try {
        auto snapshot = huc0_analyze(request);
        for (auto &diag : snapshot.diagnostics()) {
            CHECK(!diag.message().empty());
            if (diag.span)
                CHECK(diag.span.end <= snapshot.sources()[diag.span.file].buffer->size());
        }
    } catch (const std::exception &e) {
        throw std::runtime_error(std::string(e.what()) + "\n" + request.overlays.begin()->second);
    }
}

TEST(incomplete_programs) {
    // Simulate incomplete buffers produced by editing, including broken
    // member paths, declarations with missing types, and cut-off comments.
    std::string s = R"(module editing;
struct A {
    let mut x: i32;
    fn init(&mut self, x: i32) : x = x {}
    fn get(&self) -> i32 { return self.x; }
}
fn main() -> i32 {
    let mut a: A = A(1);
    let p: mut A* = &a;
    for (let mut i: i32 = 0; i < 8; i += 1) { p->x += i; }
    return p->get();
}
/* comment */)";
    for (size_t i = 0; i < s.size(); i += 3)
        analyze(s.substr(0, i));
    for (auto tail : {"extern \"C\" { int bad;", "struct X { let n: X; }", "let a: i32 = 0x;",
                      "fn f()->void { (old ); }", "fn f()->void { let a: i32; drop x; }"})
        analyze("module editing;\n" + std::string(tail));
}
TEST(incomplete_control_and_data) {
    std::string source = R"(module editing;
enum Tag:u8{empty,active,other=Tag::active+1,ready=Tag::active}
union Value{let mut a:i32;let mut b:f32;}
struct Box{let mut tag:Tag;let mut data:Value;}
let offset:usize=offset_of<Box>(.data.a);
fn read(p:Box*)->i32 {
    label again: switch(p->tag) {
        case Tag::empty { return 0; }
        case Tag::ready { return bit_as<i32>(p->data.b); }
        else { goto again; }
    }
})";
    for (size_t i = 0; i <= source.size(); i += 3)
        analyze(source.substr(0, i));
}
TEST(parser_mutation) {
    std::mt19937 random(0x42ee);
    auto source = test::read(HUC_TEST_ROOT "/docs/huc0/examples/assignment-order.huc0");
    for (int n = 0; n < 256; ++n) {
        auto edited = source;
        auto at = random() % source.size();
        if (n % 2)
            edited.erase(at, 1 + random() % 45);
        else
            edited.insert(at, 1 + random() % 4, ";(){}[] *&_=\"'<>#0123"[random() % 21]);
        Sources files;
        auto file = files.add("editing.huc0", std::move(edited));
        syntax::Tree tree;
        Diagnostics d;
        auto parsed = syntax::parse(tree, file, files, d);
        CHECK(parsed.tokens.back().kind == syntax::TokenKind::End);
    }
}
TEST(analysis_isolation) {
    // Concurrent callers intentionally share logical filenames and module names.
    std::string main = "module shared; import sub; fn main()->i32 {return sub::f();}";
    for (int i = 1; i <= 8; ++i) {
        AnalysisRequest r{.root = "shared.huc0",
                          .overlays = {{"shared.huc0", main},
                                       {"sub.huc0", "module sub; pub fn f()->i32{return " +
                                                        std::to_string(i) + ";}"}}};
        auto a = huc0_analyze(r);
        test::valid(a);
        auto f = a.symbol_at(a.sources().find(r.root).value(), main.find("f()"));
        CHECK(f.has_value());
        CHECK(a.sources()[f->definition.file].buffer->find(std::to_string(i) + ";") !=
              std::string::npos);
    }
}
} // namespace

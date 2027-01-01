#include "huc1/Output.h"
#include "support/Programs.h"
namespace {
using namespace huc;
namespace fs = std::filesystem;
std::string print_file(std::string text) {
    Huc1ExpandRequest request;
    request.root = "x.huc0";
    Sources sources;
    auto file = sources.add(request.root, text);
    Diagnostics diagnostics;
    syntax::Tree tree;
    auto parsed = syntax::parse(tree, file, sources, diagnostics);
    if (diagnostics.failed())
        throw std::runtime_error(render(diagnostics.all().front(), sources));
    stage::Text in, out;
    in.append(text, {file, 0, static_cast<uint32_t>(text.size())});
    stage::Emitter printer{request, diagnostics, out, in};
    stage::print(printer, tree, parsed, sources);
    CHECK(!diagnostics.failed());
    return out.bytes;
}
void roundtrip(const fs::path &path, std::string input, AnalysisRequest req = {}) {
    auto output = print_file(input);
    if (print_file(output) != output)
        throw std::runtime_error(path.string() + ": unstable printing\n" + output);
    req.root = path;
    req.overlays[path] = input;
    auto before = huc0_analyze(req);
    test::valid(before);
    req.overlays[path] = output;
    auto after = huc0_analyze(req);
    test::valid(after);
    // Position intrinsics deliberately observe their new line numbers.
    if (input.find("source_line") == std::string::npos &&
        input.find("staged_line") == std::string::npos &&
        input.find("__LINE__") == std::string::npos && before.mir_dump() != after.mir_dump())
        throw std::runtime_error(path.string() + ": printed program changed MIR\n" + output);
}

TEST(printer_grouping) {
    auto text = R"(module test;
fn f(x:i32)->i32{return x;}
fn pair(a:i32,b:i32)->i32{return a-b;}
fn test(a:i32,b:i32,c:i32)->i32{
    let one: i32 = f((old a));
    let many: i32 = pair((old a), (old b));
    if ((a > 0)) { { f((a)); } }
    switch(b) {case 0 {} else { if (b>0) { f((-(-a))); } }}
    { goto done; label done: {} }
    { goto done; label done: {} }
    return ((a + b) * c) - (a - (b - c));
}
fn shadow(x: i32)->i32 { { let x:i32=5;return x;} }
fn last()->void { {let n:i32=7; f(n);} {} }
)";
    auto out = print_file(text);
    CHECK(out.find("f(old a)") != std::string::npos);
    CHECK(out.find("pair((old a), (old b))") != std::string::npos);
    CHECK(out.find("if (a > 0) {\n        f(a);") != std::string::npos);
    CHECK(out.find("else {\n            if (b > 0)") != std::string::npos);
    CHECK(out.find("f(- -a)") != std::string::npos);
    CHECK(out.find("return (a + b) * c - (a - (b - c));") != std::string::npos);
    CHECK(out.find("fn last() -> void {\n    let n: i32 = 7;") != std::string::npos);
    roundtrip("test.huc0", text);
}

} // namespace

void test::printer_roundtrip(const huc::AnalysisRequest &request) {
    auto it = request.overlays.find(request.root);
    roundtrip(request.root, it == request.overlays.end() ? test::read(request.root) : it->second,
              request);
}

#include "support/Programs.h"
#include "huc/front/Syntax.h"
#include <algorithm>

namespace test {
namespace fs = std::filesystem;
namespace {
void replace(std::string &src, std::string_view old, std::string_view replacement) {
    auto pos = src.find(old);
    CHECK(pos != src.npos);
    src.replace(pos, old.size(), replacement);
}

// These two reference snippets intentionally depend on illustrative APIs.
bool illustrative(const fs::path &path) {
    return path.stem() == "ownership" || path.stem() == "value-semantics";
}
// Keep substitutions confined to tests. HUC0 has no overloaded println.
std::string fixture(Program &program, const fs::path &path) {
    std::string source = read(path);
    if (path.stem() == "ownership") {
        replace(source, "import std.io as io;", R"(import std.io as io;
fn probable_open_widget(n: i32) -> i32 {return n;}
fn probable_close_widget(n: i32) -> void {io::println(-n);})");
    } else {
        for (auto arity : {3, 3, 1, 2, 2, 1, 0, 3, 1, 1, 1, 1, 1}) {
            auto call = "io::println(";
            replace(source, call, "io::p" + std::to_string(arity) + "(");
        }
        program.request.overlays[program.tmp.path / "std/memory.huc0"] = R"(module std.memory;
extern "C" {
#include <stdlib.h>
#include <string.h>
}
pub fn allocate_zeroed_bytes(n: usize) -> mut u8* {return c::calloc(n, 1);}
pub fn fill_bytes(p:mut u8*, v:u8, n:usize)->void{c::memset(p,v,n);}
pub fn copy_bytes(to:mut u8*, from:u8*, n:usize)->void{c::memcpy(to,from,n);}
pub fn free_raw_bytes(p:mut u8*, n:usize)->void{c::free(p);}
)";
    }
    program.request.overlays[program.tmp.path / "std/io.huc0"] = R"(module std.io;
extern "C" {
#include <stdio.h>
}
pub fn println(x:i32)->void { c::printf("%d\n",x); }
pub fn p0(x:bool)->void { c::printf("%d\n",x); }
pub fn p1(x:i32)->void { c::printf("%d\n",x); }
pub fn p2(x:i32,y:i32)->void { c::printf("%d %d\n",x,y); }
pub fn p3(x:i32,y:i32,z:i32)->void { c::printf("%d %d %d\n",x,y,z); }
)";
    program.source(std::move(source));
    return path.stem() == "ownership"
               ? "42\n42\n42\n42\n-42\n11\n42\n-42\n-11\n"
               : "10 10 10\n7 7 7\n42\n42 42\n1 0\n0\n1\n1 2 0\n21\n3\n34\n21\n34\n";
}

void native(const fs::path &path, huc::OptimizationLevel level) {
    Program test(level);
    test.request.root = path;
    std::string expected;
    if (illustrative(path))
        expected = fixture(test, path);
    else if (auto out = fs::path(path).replace_extension(".out"); fs::exists(out))
        expected = read(out);
    if (auto c = fs::path(path).replace_extension(".c"); fs::exists(c)) {
        auto object = (test.tmp.path / "c-fixture.o").string();
        success(huc::driver::execute({HUC_GCC, "-std=c17", "-Wall", "-Werror",
                                      level == huc::OptimizationLevel::O0 ? "-O0" : "-O2", "-c",
                                      c.string(), "-o", object}));
        test.options.libraries.push_back(object);
    }
    auto result = test.compile();
    auto ir = read(*result.find(huc::ArtifactKind::IR));
    CHECK(ir.find("target triple") != ir.npos);
    CHECK(fs::file_size(*result.find(huc::ArtifactKind::Bitcode)) > 0);
    auto actual = test.run();
    if (actual != expected)
        throw std::runtime_error("expected:\n" + expected + "received:\n" + actual);
}
using Expected = std::vector<std::pair<unsigned, std::string>>;
huc::Analysis compare(const huc::AnalysisRequest &req, Expected expected) {
    auto result = huc::huc0_analyze(req);
    Expected actual;
    for (auto &d : result.diagnostics()) {
        CHECK(d.span);
        auto &file = result.sources()[d.span.file];
        CHECK(file.path == req.root);
        CHECK(d.span.begin <= d.span.end && d.span.end <= file.buffer->size());
        CHECK(!d.message().empty());
        auto code = std::string(huc::diag::lookup(d.id).code);
        actual.emplace_back(file.locate(d.span.begin).line, code);
        for (auto &note : d.notes) {
            CHECK(!note.message().empty());
            if (note.span)
                CHECK(note.span.end <= result.sources()[note.span.file].buffer->size());
        }
    }
    std::sort(actual.begin(), actual.end());
    std::sort(expected.begin(), expected.end());
    if (expected.empty() || actual != expected) {
        std::string list;
        for (auto &[n, code] : expected)
            list += std::to_string(n) + " " + code + "\n";
        throw std::runtime_error("expected in " + req.root.filename().string() + "\n" + list +
                                 "received\n" + messages(result));
    }
    return result;
}
void diagnostic(const fs::path &path) {
    const auto source = read(path);
    huc::AnalysisRequest req{.root = path};
    req.warnings.optional = path.parent_path().filename() == "optional";
    Expected expected;
    // The first error stops the run, so a negative program is checked once
    // for each marked line, with all other marked lines left empty.
    std::string unmarked;
    std::vector<std::pair<size_t, std::string>> marked;
    std::istringstream lines(source);
    std::string line;
    for (unsigned n = 1; std::getline(lines, line); ++n) {
        auto i = line.find("//~ ");
        if (i == std::string::npos) {
            unmarked += line + "\n";
            continue;
        }
        marked.emplace_back(unmarked.size(), line);
        unmarked += "\n";
        std::istringstream words(line.substr(i + 4));
        std::string code;
        while (words >> code)
            expected.emplace_back(n, code);
    }
    if (path.parent_path().filename() == "negative") {
        CHECK(!marked.empty() && marked.size() == expected.size());
        for (size_t i = 0; i < marked.size(); ++i) {
            auto &[at, text] = marked[i];
            req.overlays[path] = std::string(unmarked).insert(at, text);
            CHECK(!compare(req, {expected[i]}).succeeded());
        }
        return;
    }
    auto result = compare(req, expected);
    valid(result);
    auto disabled = req;
    for (auto &[n, code] : expected)
        disabled.warnings.overrides[code] = false;
    auto quiet = huc::huc0_analyze(disabled);
    valid(quiet);
    CHECK(quiet.diagnostics().empty());
    CHECK(result.mir_dump() == quiet.mir_dump());
    req.warnings.as_errors = true;
    auto strict = huc::huc0_analyze(req);
    CHECK(!strict.succeeded());
    CHECK(strict.diagnostics().size() == expected.size()); // Warnings never stop the run.
    CHECK(strict.diagnostics().front().promoted);
}
// Each spelling mistake must give an error at the edit.
void misspelled(const fs::path &path) {
    using namespace huc;
    const auto source = read(path);
    AnalysisRequest req{.root = path, .overlays = {{path, source}}};
    const auto program = huc0_analyze(req);
    valid(program);
    const auto file = program.sources().find(path).value();
    auto check = [&](Span site) {
        auto &text = req.overlays.at(path);
        text = source;
        text.insert(site.end, "_typo");
        auto result = huc0_analyze(req);
        auto &diags = result.diagnostics();
        if (diags.size() == 1 && diags.front().is_error()) {
            auto where = diags.front().span;
            if (where && result.sources()[where.file].path == path && where.begin < site.end &&
                site.begin < where.end)
                return;
        }
        throw std::runtime_error(
            "expected one error at " + source.substr(site.begin, site.end - site.begin) +
            "_typo on line " + std::to_string(program.sources()[file].locate(site.begin).line) +
            "\n" + messages(result));
    };
    // Built-in types and attributes have no declaration to look up.
    Sources files;
    syntax::Tree tree;
    Diagnostics diags;
    auto parsed = syntax::parse(tree, files.add(path, source), files, diags);
    for (auto &token : parsed.tokens) {
        if (token.kind == syntax::TokenKind::Builtin)
            check(token.span);
        else if (auto name = program.symbol_at(file, token.span.begin);
                 name && !name->is_declaration)
            check(name->occurrence);
    }
    auto attributes = [&](const syntax::Attributes &list) {
        for (auto &attr : list) {
            check(attr.name.span);
            if (attr.name.text == "callconv")
                check(attr.args.at(0).span);
        }
    };
    for (auto &decl : tree.decls)
        attributes(decl.attributes);
    for (auto &type : tree.types)
        attributes(type.attributes);
    for (auto &stmt : tree.statements) {
        attributes(stmt.attributes);
        attributes(stmt.else_attributes);
        for (auto &arm : stmt.arms)
            attributes(arm.attributes);
    }
}
} // namespace

void discover() {
    for (auto dir : {"docs/huc0/examples", "tests/execute", "tests/abi", "tests/negative",
                     "tests/warnings", "tests/optional"}) {
        auto base = fs::path(HUC_TEST_ROOT) / dir;
        if (!fs::exists(base))
            continue;
        for (auto &file : fs::directory_iterator(base)) {
            auto path = file.path();
            if (path.extension() != ".huc0")
                continue;
            auto name = path.parent_path().filename().string() + "/" + path.stem().string();
            if (name.starts_with("negative/") || name.starts_with("warnings/") ||
                name.starts_with("optional/")) {
                cases().push_back({name, [path] { diagnostic(path); }});
            } else {
                cases().push_back({"printer/" + name, [path] {
                    Program test(huc::OptimizationLevel::O0);
                    test.request.root = path;
                    if (illustrative(path))
                        fixture(test, path);
                    printer_roundtrip(test.request);
                }});
                if (!illustrative(path))
                    cases().push_back({"misspelled/" + name, [path] { misspelled(path); }});
                for (auto level : {huc::OptimizationLevel::O0, huc::OptimizationLevel::O1,
                                   huc::OptimizationLevel::O2, huc::OptimizationLevel::O3}) {
                    if (level != huc::OptimizationLevel::O0 &&
                        level != huc::OptimizationLevel::O2 && name != "execute/vectorization" &&
                        name != "abi/results")
                        continue;
                    cases().push_back({name + "/O" + std::to_string(static_cast<int>(level)),
                                       [path, level] { native(path, level); }});
                }
            }
        }
    }
}
} // namespace test

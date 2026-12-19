#include "support/Programs.h"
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
    if (path.stem() == "ownership" || path.stem() == "value-semantics")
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
void diagnostic(const fs::path &path) {
    const auto source = read(path);
    huc::AnalysisRequest req{.root = path};
    req.warnings.optional = path.parent_path().filename() == "optional";
    auto result = huc::huc0_analyze(req);
    using Expected = std::pair<unsigned, std::string>;
    std::vector<Expected> actual, expected;
    for (auto &d : result.diagnostics()) {
        CHECK(d.span);
        auto &file = result.sources()[d.span.file];
        CHECK(file.path == path);
        CHECK(d.span.begin <= d.span.end && d.span.end <= source.size());
        CHECK(!d.message().empty());
        auto code = std::string(huc::diag::lookup(d.id).code);
        actual.emplace_back(file.locate(d.span.begin).line, code);
        for (auto &note : d.notes) {
            CHECK(!note.message().empty());
            if (note.span)
                CHECK(note.span.end <= result.sources()[note.span.file].buffer->size());
        }
    }
    std::istringstream lines(source);
    std::string line;
    for (unsigned n = 1; std::getline(lines, line); ++n) {
        auto i = line.find("//~ ");
        if (i == std::string::npos)
            continue;
        std::istringstream words(line.substr(i + 4));
        std::string code;
        while (words >> code)
            expected.emplace_back(n, code);
    }
    std::sort(actual.begin(), actual.end());
    std::sort(expected.begin(), expected.end());
    if (expected.empty() || actual != expected) {
        std::string list;
        for (auto &[n, code] : expected)
            list += std::to_string(n) + " " + code + "\n";
        throw std::runtime_error("expected in " + path.filename().string() + "\n" + list +
                                 "received\n" + messages(result));
    }
    if (path.parent_path().filename() == "negative") {
        CHECK(!result.succeeded());
        return;
    }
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
    CHECK(strict.diagnostics().front().promoted);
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
            } else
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
} // namespace test

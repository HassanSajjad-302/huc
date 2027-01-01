#include "driver/Command.h"
#include "support/Programs.h"
#include "llvm/Support/JSON.h"

namespace {
using namespace huc;
struct Invocation {
    std::ostringstream out, err;
    int status;
    Invocation(std::vector<std::string> args) : status(driver::run(args, out, err)) {}
    void ok() const {
        if (status)
            throw std::runtime_error(err.str());
    }
};
TEST(driver_usage) {
    Invocation version({"--version"});
    version.ok();
    CHECK(version.out.str().find("23.1.5") != std::string::npos);
    CHECK(Invocation({"stage", "demo.huc0"}).status == 2);
    CHECK(Invocation({"stage", "missing.huc1"}).status == 1);
    CHECK(Invocation({"lower", "demo.huc0", "--out-dir"}).status == 2);
    CHECK(Invocation({"check", "a.huc0", "--emit-bc"}).status == 2);
    CHECK(Invocation({"build", "a.huc0", "-Wno-unknown-warning"}).status == 2);
}
TEST(driver_diagnostics) {
    std::string path = HUC_TEST_ROOT "/tests/negative/relocation.huc0";
    Invocation bad({"check", path, "--diagnostics=json"});
    CHECK(bad.status == 1);
    auto diag = llvm::json::parse(bad.err.str());
    if (!diag)
        throw std::runtime_error(llvm::toString(diag.takeError()));
    auto *entry = diag->getAsObject();
    CHECK(entry && entry->getString("code").value() == "err-inactive-root");
    CHECK(entry->getObject("arguments")->getString("place").value() == "item");
    CHECK(entry->getObject("range")->getInteger("line").value() == 8);
    auto &notes = *entry->getArray("notes");
    CHECK(notes.size() >= 2);
    auto &branch = *notes[1].getAsObject();
    CHECK(branch.getString("code").value() == "note-branch");
    CHECK(branch.getObject("range")->getInteger("line").value() == 7);
    CHECK(branch.getObject("range")->getInteger("column").value() == 9);
    CHECK(bad.out.str().empty());
    path = HUC_TEST_ROOT "/tests/warnings/globals.huc0";
    Invocation strict({"check", path, "-Werror"});
    CHECK(strict.status == 1);
    CHECK(strict.err.str().find("error [warn-global-order]") != std::string::npos);
    Invocation quiet({"check", path, "-Werror", "-Wno-global-order"});
    quiet.ok();
    CHECK(quiet.err.str().empty());
}
TEST(driver_files) {
    test::Directory root;
    auto dir = root.path / "folder with spaces";
    auto output = dir / "result";
    auto src = dir / "input file.huc0";
    auto record = dir / "module record.json";
    std::filesystem::create_directories(dir / "libs");
    std::ofstream(dir / "libs/ops.huc0") << R"(module ops;
extern "C" {enum {limit = LIMIT};}
pub fn total() -> i32 {return c::limit;}
)";
    std::ofstream(src)
        << "module demo.answer; import ops; fn main()->i32{return ops::total()-42;}\n";
    std::vector<std::string> args{
        "check",      src.string(), "--import-root", (dir / "libs").string(),
        "-DLIMIT=42", "--dump-mir", "--out-dir",     output.string()};
    Invocation check(args);
    check.ok();
    CHECK(check.out.str().find("fn demo.answer::main") != std::string::npos);
    CHECK(!std::filesystem::exists(output));
    args.front() = "lower";
    args.insert(args.end(),
                {"--write-dep-record", record.string(), "--emit-bc", "--emit-obj", "-O1"});
    Invocation(args).ok();
    CHECK(std::filesystem::exists(record));
    for (auto file : {"answer.ll", "answer.huc.map", "answer.bc", "answer.o"})
        CHECK(std::filesystem::file_size(output / "demo" / file) > 0);
    auto exe = dir / "the program";
    Invocation build({"build", src.string(), "--out-dir", output.string(), "--import-root",
                      (dir / "libs").string(), "--dep-record", record.string(), "-O2", "-g", "-o",
                      exe.string(), "--no-source-map"});
    build.ok();
    CHECK(!std::filesystem::exists(output / "llvm/demo/answer.huc.map"));
    test::success(driver::execute({exe.string()}));
}
} // namespace

TEST(driver_stage_output_collisions) {
    test::Directory dir;
    auto source = dir.path / "main.huc1";
    auto imported = dir.path / "base.huc1";
    auto out = dir.path / "output";
    auto map = out / "huc0/app.huc0.map";
    std::ofstream(source) << "module app; import base; fn main()->i32{return base::answer()-42;}";
    std::ofstream(imported) << "module base; pub fn answer()->i32{return 42;}";
    auto main_text = test::read(source), base_text = test::read(imported);
    for (auto &path : {source, imported, map}) {
        for (auto option : {"-o", "--write-dep-record"}) {
            Invocation bad(
                {"build", source.string(), "--out-dir", out.string(), option, path.string()});
            CHECK(bad.status == 1);
            CHECK(bad.err.str().find("err-output") != std::string::npos);
            CHECK(test::read(source) == main_text && test::read(imported) == base_text);
            auto json = llvm::json::parse(test::read(map));
            CHECK(json && json->getAsObject()->getArray("ranges"));
        }
    }
}

TEST(driver_output_collisions) {
    test::Directory dir;
    auto source = dir.path / "main.huc0";
    auto input = dir.path / "file.h";
    auto ir = dir.path / "app.ll";
    std::ofstream(input) << "enum {value = 42};\n";
    std::ofstream(source) << R"(module app;
extern "C" {
#include "file.h"
}
fn main()->i32{return c::value-42;})";
    auto original = test::read(source);
    auto header = test::read(input);
    std::ofstream(ir) << "previous output";
    for (auto &name : {source, input, ir}) {
        Invocation collision({"lower", source.string(), "--out-dir", dir.path.string(),
                              "--write-dep-record", name.string()});
        CHECK(collision.status == 1);
        CHECK(collision.err.str().find("err-output") != std::string::npos);
        CHECK(test::read(source) == original);
        CHECK(test::read(input) == header);
        CHECK(test::read(ir) == "previous output");
    }
    Invocation bad(
        {"build", source.string(), "--out-dir", dir.path.string(), "-o", source.string()});
    CHECK(bad.status == 1);
    CHECK(test::read(source) == original);
    CHECK(!std::filesystem::exists(dir.path / "app.huc.map"));
    for (auto &file : std::filesystem::directory_iterator(dir.path))
        CHECK(file.path().filename().string().find(".tmp-") == std::string::npos);
}

// The word means the processor of this computer, for HUC code and for C code.
TEST(driver_native_processor) {
    test::Directory dir;
    auto source = dir.path / "app.huc0";
    std::ofstream(source) << R"(module app;
extern "C" {static int twice(int n){return n*2;}}
fn main()->i32{return c::twice(3)-6;}
)";
    auto out = dir.path / "out";
    Invocation({"lower", source.string(), "--cpu", "native", "--out-dir", out.string()}).ok();
    auto text = test::read(out / "app.ll");
    CHECK(text.find("\"target-cpu\"=\"native\"") == text.npos);
    Invocation wrong({"lower", source.string(), "--cpu", "abacus", "--out-dir", out.string()});
    CHECK(wrong.status == 1 && wrong.err.str().find("abacus") != std::string::npos);
}

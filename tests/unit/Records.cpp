#include "support/Programs.h"

using namespace huc;
namespace {
void changed(const AnalysisRequest &r) {
    auto a = huc0_analyze(r);
    CHECK(!a.succeeded());
    for (auto &d : a.diagnostics())
        if (d.id == D::err_c_input_changed)
            return;
    throw std::runtime_error(test::messages(a));
}
} // namespace

TEST(records_replay) {
    test::Program app(OptimizationLevel::O1);
    app.source(R"(module app;
extern "C" {
#include "data.h"
#if __has_include("extra.h")
# define EXTRA 2
#else
# define EXTRA 1
#endif
int answer(void) { return TOTAL + EXTRA; }
}
fn main() -> i32 {return c::answer() - 42;})");
    auto header = app.tmp.path / "data.h";
    app.request.overlays[header] = "#define TOTAL 41\n";
    auto record = app.tmp.path / "inputs.json";
    app.request.write_dependency_record = record;
    app.compile();
    auto before = test::read(record);
    app.compile();
    CHECK(before == test::read(record));
    app.request.write_dependency_record.reset();
    app.request.dependency_record = record;
    app.request.optimization = OptimizationLevel::O2;
    app.compile();
    CHECK(app.run().empty());
    app.request.optimization = OptimizationLevel::O0;
    changed(app.request);
    app.request.optimization.reset();
    test::valid(huc0_analyze(app.request));
    app.request.overlays[header] = "#define TOTAL 12\n";
    changed(app.request);
    app.request.overlays[header] = "#define TOTAL 41\n";
    app.request.overlays[app.tmp.path / "extra.h"] = "";
    changed(app.request);
}
TEST(records_flattened_root) {
    test::Program app(OptimizationLevel::O0);
    app.source(R"(module app;
import math;
extern "C" { int result(void) {return ANSWER + delta();} }
fn main() -> i32 {return c::result()-42;})");
    app.request.overlays[app.tmp.path / "math.huc0"] = R"(module math;
extern "C" {
#define ANSWER 41
int delta(void){return 1;}
})";
    auto record = app.tmp.path / "modules.json";
    app.request.write_dependency_record = record;
    app.compile();
    CHECK(app.run().empty());
    auto lib = app.request.overlays.at(app.tmp.path / "math.huc0");
    auto root = app.request.overlays.at(app.request.root);
    app.request.overlays.clear();
    app.source("module app;\n" + lib + "\nmodule app;\n" + root.substr(root.find("extern")));
    app.request.write_dependency_record.reset();
    app.request.dependency_record = record;
    app.compile();
    CHECK(app.run().empty());
    app.request.dependency_record.reset();
    CHECK(!huc0_analyze(app.request).succeeded());
}
TEST(records_reject_malformed) {
    test::Program app(OptimizationLevel::O0);
    app.source("module a; fn main()->i32{return 0;}");
    auto path = app.tmp.path / "bad.json";
    std::ofstream(path) << "{not a record}";
    app.request.dependency_record = path;
    auto analysis = huc0_analyze(app.request);
    CHECK(!analysis.succeeded());
    CHECK(analysis.diagnostics().front().id == D::err_input);
}

TEST(records_embed) {
    test::Program app(OptimizationLevel::O2);
    app.source(R"(module app;
extern "C" {
static const unsigned char data[] = {
#embed "bytes.dat"
};
static int count(void){return sizeof(data);}
}
fn main()->i32{return c::count()-3;})");
    auto file = app.tmp.path / "bytes.dat";
    app.request.overlays[file] = std::string("a\0z", 3);
    auto record = app.tmp.path / "inputs.json";
    app.request.write_dependency_record = record;
    app.compile();
    CHECK(app.run().empty());
    CHECK(test::read(record).find("bytes.dat") != std::string::npos);
    app.request.write_dependency_record.reset();
    app.request.dependency_record = record;
    app.request.optimization = OptimizationLevel::O3;
    test::valid(huc0_analyze(app.request));
    app.request.overlays[file] = "xyz";
    changed(app.request);
}

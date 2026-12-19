#include "support/Programs.h"
#include <atomic>
#include <thread>

using namespace huc;
TEST(analysis_overlay_revision) {
    AnalysisRequest r{.root = "app.huc0"};
    std::string data =
        "module app; fn f() -> i32; fn g() -> i32 {return f();} fn f() -> i32 {return 42;}";
    r.overlays[r.root] = data;
    auto a = huc0_analyze(r);
    test::valid(a);
    auto id = a.sources().find(r.root).value();
    auto where = data.find("f();");
    auto f = a.symbol_at(id, where);
    CHECK(f && f->name == "f");
    CHECK(f->declaration.begin == data.find("f()"));
    CHECK(f->definition.begin == data.rfind("f()"));
    CHECK(a.references(id, where).size() == 3);
    CHECK(a.type_at(id, data.find("42")).value() == "i32");
    r.overlays[r.root] =
        "module app; fn broken() -> i32 {let v: = ; } fn good() -> i32 {return 7;}";
    auto b = huc0_analyze(r);
    CHECK(!b.succeeded());
    CHECK(b.symbol_at(id, r.overlays[r.root].find("good"))->name == "good");
    CHECK(a.symbol_at(id, where)->definition == f->definition);
}
TEST(analysis_cancellation) {
    std::stop_source source;
    AnalysisRequest request{.root = "cancel.huc0", .overlays = {{"cancel.huc0", "module x;"}}};
    request.cancellation = source.get_token();
    source.request_stop();
    auto snapshot = huc0_analyze(request);
    CHECK(snapshot.cancelled() && !snapshot.succeeded());
    CHECK(!snapshot.type_at(FileId{0}, 0));
    CHECK(!snapshot.symbol_at(FileId{0}, 0));
    CHECK(snapshot.declarations(FileId{0}).empty());
    CHECK(!snapshot.layout_at(FileId{0}, 0));
    CHECK(!snapshot.control_flow_at(FileId{0}, 0));
}
TEST(compiler_reproducibility) {
    test::Program p(OptimizationLevel::O2);
    p.source("module demo.test; fn main() -> i32 {return 42;}");
    auto first = p.compile();
    std::vector<std::string> expected;
    for (auto &file : first.artifacts)
        expected.push_back(test::read(file.path));
    auto again = p.compile();
    for (size_t i = 0; i < again.artifacts.size(); ++i)
        CHECK(expected.at(i) == test::read(again.artifacts[i].path));
    CHECK(first.analysis.mir_dump() == again.analysis.mir_dump());
}

TEST(analysis_inherited_method) {
    AnalysisRequest request{.root = "app.huc0"};
    auto &src = request.overlays[request.root];
    src = R"(module app;
struct [virtual] Base { fn [virtual] key(&self) -> i32 { return 7; } }
struct Leaf : Base {}
let slot: fn [virtual] (Leaf*) -> i32 = Leaf::key;
let impl_addr: fn(Leaf*) -> i32 = Leaf::key;
)";
    auto snapshot = huc0_analyze(request);
    test::valid(snapshot);
    auto id = snapshot.sources().find(request.root).value();
    auto first = src.find("key;");
    auto second = src.rfind("key;");
    CHECK(snapshot.symbol_at(id, first)->definition.begin == src.find("key("));
    CHECK(snapshot.type_at(id, first).value() == "fn [virtual](Leaf*) -> i32");
    CHECK(snapshot.type_at(id, second).value() == "fn(Leaf*) -> i32");
    CHECK(snapshot.references(id, first).size() == 3);
}

TEST(analysis_revision_index) {
    AnalysisRequest req{.root = "app.huc0", .revision = 51};
    auto &root = req.overlays[req.root];
    root = "module app; pub import lib.core as api; fn get(n:i32)->i32{return api::read(n);}";
    auto &lib = req.overlays["lib/core.huc0"];
    lib = R"(module lib.core;
extern "C" {
#include "config.h"
}
pub fn read(x:i32)->i32 { return c::coefficient*x; })";
    req.overlays["lib/config.h"] = "enum {coefficient = 2};";
    auto first = huc0_analyze(req);
    test::valid(first);
    auto file = first.sources().find(req.root).value();
    CHECK(first.revision() == 51);
    auto &graph = first.dependencies();
    CHECK(graph.modules.size() == 2 && graph.modules.front().name == "lib.core");
    auto &edge = graph.modules.back().imports.at(0);
    CHECK(edge.alias == "api" && edge.reexport && edge.module == "lib.core");
    CHECK(first.sources().text(edge.site) == "pub import lib.core as api;");
    CHECK(first.type_at(file, root.find("i32")).value() == "i32");
    auto read = first.symbol_at(file, root.find("read")).value();
    CHECK(first.sources().text(read.definition) == "read");
    CHECK(first.references(file, root.find("read")).size() == 2);
    CHECK(!first.type_at(file, root.size()));
    CHECK(!first.symbol_at(FileId{99}, 0));
    CHECK(graph.c_files.size() == 1 && graph.c_files[0].module == "lib.core");
    req.overlays["lib/config.h"] = "enum {coefficient = 3};";
    ++req.revision;
    auto next = huc0_analyze(req);
    test::valid(next);
    CHECK(next.revision() == 52 && first.revision() == 51);
    CHECK(graph.c_files[0].digest != next.dependencies().c_files.at(0).digest);
    CHECK(graph.modules[0].digest == next.dependencies().modules[0].digest);
}

TEST(analysis_new_names) {
    AnalysisRequest r{.root = "app.huc0"};
    auto &src = r.overlays[r.root];
    src = R"(module app;
import core as api;
struct Frame;
let off:usize=offset_of<Frame>(.cell.value);
struct Frame {let cell:api::Cell;}
fn run(tag:api::Kind)->i32{
    let done:i32=3;
    goto done;
    label done: switch(tag){
        case api::Kind::on { return done; }
        case api::Kind::off { return 0; }
    }
}
fn call()->i32{return api::panic();}
)";
    auto &lib = r.overlays["core.huc0"];
    lib = R"(module core;
pub enum Kind:u8{off,on}
pub union Cell{let mut value:i32;}
pub fn panic()->i32{return 7;}
)";
    auto snapshot = huc0_analyze(r);
    test::valid(snapshot);
    auto file = snapshot.sources().find(r.root).value();
    auto other = snapshot.sources().find("core.huc0").value();
    auto label = snapshot.symbol_at(file, src.find("done;")).value();
    CHECK(label.declaration.begin == src.find("done: switch"));
    CHECK(snapshot.references(file, label.declaration.begin).size() == 2);
    CHECK(snapshot.symbol_at(file, src.rfind("done;"))->declaration.begin == src.find("done:i32"));
    auto member = snapshot.symbol_at(file, src.find("value")).value();
    CHECK(member.definition.file == other && member.definition.begin == lib.find("value"));
    auto tag = snapshot.symbol_at(file, src.find("on {")).value();
    CHECK(tag.definition.file == other && tag.definition.begin == lib.find("on}"));
    CHECK(snapshot.type_at(file, src.find("on {")).value() == "Kind");
    CHECK(snapshot.type_at(file, src.find("offset_of")).value() == "usize");
    CHECK(snapshot.symbol_at(file, src.find("panic"))->definition.file == other);
    CHECK(snapshot.syntax_dump().find("switch") != std::string::npos);
    CHECK(snapshot.mir_dump().find("switch") != std::string::npos);
}

TEST(analysis_shared_snapshot) {
    test::Program p(OptimizationLevel::O0);
    p.request.root = HUC_TEST_ROOT "/tests/debug/choices.huc0";
    auto result = p.compile();
    const auto file = result.analysis.sources().find(p.request.root).value();
    auto &source = *result.analysis.sources()[file].buffer;
    auto here = static_cast<uint32_t>(source.find("return v;"));
    auto tag = static_cast<uint32_t>(source.find("Kind"));
    auto use = static_cast<uint32_t>(source.find("->integer")) + 2;
    std::atomic<unsigned> successes{0};
    {
        std::vector<std::jthread> readers;
        for (unsigned i = 0; i < 8; ++i) {
            readers.emplace_back([&, snapshot = result.analysis, map = result.instructions] {
                for (int n = 0; n < 20; ++n) {
                    auto matches = map.for_source({file, here, here + 9});
                    auto symbol = snapshot.symbol_at(file, use);
                    auto layout = snapshot.layout_at(file, tag);
                    auto flow = snapshot.control_flow_at(file, here);
                    if (matches.empty() || map.at(matches[0].begin) != matches[0] || !symbol ||
                        symbol->name != "integer" || !layout || layout->size != 1 || !flow ||
                        flow->function.name != "inspect")
                        return;
                }
                ++successes;
            });
        }
    }
    CHECK(successes == 8);
}

#include "huc/huc0/Compiler.h"
#include "huc/huc1/Compiler.h"
#include "support/Test.h"
#include <set>

using namespace huc;

// Exercise both boundaries with only installed headers. An editor can
// set a breakpoint at one source position, pick one unrolled occurrence
// and follow it into a separately compiled program.
TEST(public_stage_saved_code) {
    Huc1ExpandRequest req;
    req.root = "sample.huc1";
    auto &program = req.overlays[req.root];
    program = R"(module sample;
fn1 add(){return meta::local{total+=1;};}
fn twice<T:auto>()->T{
    let mut total:T=0;
    let1 saved:meta::Code=#add();
    for1(let1 mut i:usize=0;i<2;i+=1){#saved;}
    return total;
}
fn main()->i32{return twice<i32>()-2;}
)";
    auto result = huc1_expand(req);
    CHECK(result.succeeded());
    auto file = result.sources().find(req.root).value();
    std::set<uint32_t> rounds;
    for (auto &r : result.expansions_at(file, program.find("total+="))) {
        if (result.output().substr(r.begin, r.end - r.begin) != "total")
            continue;
        std::set<std::string> requests;
        for (auto id : result.sources().trace(r.origin)) {
            if (auto round = result.sources().origins[id].iteration)
                rounds.insert(*round);
            if (auto it = result.specializations().find(id); it != result.specializations().end())
                requests.insert(it->second.name);
        }
        CHECK(requests.contains("sample::twice") && requests.contains("sample::add"));
    }
    CHECK(rounds == std::set<uint32_t>({0, 1}));
}

TEST(public_stage_occurrences) {
    test::Directory tmp;
    Huc1ExpandRequest request;
    request.root = tmp.path / "editor.huc1";
    request.output_directory = tmp.path / "generated";
    request.revision = 17;
    auto &text = request.overlays[request.root];
    text = R"(module sample;
fn twice<T:auto>(x:T)->T{
    let mut total:T=0;
    for1(let1 mut i:usize=0;i<2;i+=1){total+=x;}
    return total;
}
fn main()->i32{return twice(21)+as<i32>(twice(21u8))-84;}
)";
    auto add = text.find("total+=");
    std::set<uint64_t> counters;
    request.observe = [&](const StageStop &event) {
        if (event.kind != StageStop::Kind::Prepare || event.site.begin != add)
            return;
        CHECK(event.state.revision == 17 && !event.state.specializations.empty());
        for (auto &frame : event.frames)
            for (auto &v : frame.variables) {
                CHECK(v.name != "total" && v.name != "x");
                if (v.name == "i" && v.bits)
                    counters.insert(*v.bits);
            }
    };
    auto result = huc1_expand(request);
    CHECK(result.succeeded());
    CHECK(counters == std::set<uint64_t>({0, 1}));
    Huc0CompileRequest lower;
    lower.root = *result.find(ArtifactKind::Huc0Source);
    lower.dependency_record = result.find(ArtifactKind::DependencyRecord);
    lower.output_directory = tmp.path / "llvm";
    lower.debug_info = true;
    lower.optimization = OptimizationLevel::O0;
    auto executable = huc0_compile(lower);
    CHECK(executable.succeeded());

    auto input = result.sources().find(request.root).value();
    auto generated = executable.analysis.sources().find(lower.root).value();
    std::set<std::pair<std::string, uint32_t>> places;
    std::set<uint64_t> locations;
    for (auto &range : result.expansions_at(input, add)) {
        if (range.source.begin != add ||
            result.output().substr(range.begin, range.end - range.begin) != "total")
            continue;
        CHECK(result.origin_at(range.begin)->origin == range.origin);
        std::optional<uint32_t> iteration;
        std::string argument;
        for (auto id : result.sources().trace(range.origin)) {
            if (auto n = result.sources().origins[id].iteration)
                iteration = n;
            auto it = result.specializations().find(id);
            if (it == result.specializations().end())
                continue;
            auto &info = it->second;
            CHECK(info.name == "sample::twice" && info.arguments.size() == 1);
            CHECK(result.symbols()[info.selected].name == "twice");
            CHECK(info.arguments.front().name == "T");
            argument = info.arguments.front().type;
        }
        CHECK(iteration && *iteration < 2 && (argument == "i32" || argument == "u8"));
        CHECK(places.emplace(argument, *iteration).second);
        auto end = static_cast<uint32_t>(result.output().find(';', range.begin) + 1);
        bool found = false;
        for (auto &op : executable.instructions.for_source({generated, range.begin, end})) {
            if (op.function_fallback)
                continue;
            CHECK(locations.insert(op.begin).second);
            CHECK(executable.instructions.at(op.begin) == op);
            auto *origin = result.origin_at(op.site.begin);
            CHECK(origin && origin->origin == range.origin);
            found = true;
        }
        CHECK(found);
    }
    CHECK(places.size() == 4);

    // A later unsaved edit neither writes the old output nor invalidates
    // the first revision's source or specialization table.
    request.output_directory.clear();
    request.observe = {};
    request.revision++;
    text.replace(add, 8, "total+=;");
    auto edit = huc1_expand(request);
    CHECK(!edit.succeeded() && edit.artifacts().empty());
    CHECK(result.revision() == 17 && result.succeeded());
    CHECK(result.sources()[input].buffer->find("total+=x") == add);
    CHECK(result.specializations().size() >= 2);
}

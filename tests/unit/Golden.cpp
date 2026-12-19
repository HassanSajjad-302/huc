#include "support/Programs.h"
#include "llvm/Support/JSON.h"
#include <algorithm>

namespace {
using namespace huc;
const std::filesystem::path base = HUC_TEST_ROOT "/tests/golden";

void golden(std::string_view file, std::string_view actual) {
    auto expected = test::read(base / file);
    auto [first, second] =
        std::mismatch(expected.begin(), expected.end(), actual.begin(), actual.end());
    if (first == expected.end() && second == actual.end())
        return;
    auto offset = static_cast<size_t>(first - expected.begin());
    auto line = std::count(expected.begin(), first, '\n') + 1;
    throw std::runtime_error(std::string(file) + " differs on line " + std::to_string(line) +
                             "\nexpected " + expected.substr(offset, 100) + "\nreceived " +
                             std::string(actual.substr(offset, 100)));
}
TEST(golden_compiler_passes) {
    test::Program program(OptimizationLevel::O0);
    program.request.root = base / "answer.huc0";
    auto result = program.compile();
    golden("answer.ast", result.analysis.syntax_dump());
    golden("answer.hir", result.analysis.hir_dump());
    golden("answer.mir", result.analysis.mir_dump());
    golden("answer.ll.expected", test::read(*result.find(ArtifactKind::IR)));
    golden("answer.map.expected", test::read(*result.find(ArtifactKind::SourceMap)));
    CHECK(program.run().empty());
}

TEST(source_map_ranges) {
    for (auto level : {OptimizationLevel::O0, OptimizationLevel::O2}) {
        test::Program program(level);
        // Keep an exported operation alive even when the caller is folded.
        program.source(R"(module maps.root;
import arithmetic;
fn main() -> i32 {return arithmetic::add(21, 21) - 42;}
)");
        std::string dependency = R"(module arithmetic;
pub fn [callconv(c), export, noinline] add(x: i32, y: i32) -> i32 {
    return x + y;
})";
        program.request.overlays[program.tmp.path / "arithmetic.huc0"] = dependency;
        auto result = program.compile();
        auto text = test::read(*result.find(ArtifactKind::IR));
        CHECK(text.find("huc.source") == text.npos);
        auto map = test::read(*result.find(ArtifactKind::SourceMap));
        CHECK(map.find(program.tmp.path.string()) == map.npos);
        auto parsed = llvm::json::parse(map);
        if (!parsed)
            throw std::runtime_error(llvm::toString(parsed.takeError()));
        auto *root = parsed->getAsObject();
        CHECK(root);
        auto *files = root->getArray("files");
        auto *origins = root->getArray("origins");
        auto *instructions = root->getArray("instructions");
        CHECK(files && origins && instructions && files->size() == 2);
        CHECK(instructions->size() == result.instructions.ranges().size());
        size_t index = 0;
        bool addition = false;
        int64_t previous = 0;
        for (auto &element : *instructions) {
            auto &range = *element.getAsObject();
            auto begin = range.getInteger("begin").value(), end = range.getInteger("end").value();
            CHECK(previous <= begin && begin < end && uint64_t(end) <= text.size());
            previous = end;
            auto &mapped = result.instructions.ranges()[index++];
            CHECK(mapped.begin == uint64_t(begin) && mapped.end == uint64_t(end));
            auto &position = *(*origins)[*range.getInteger("origin")].getAsObject();
            CHECK(position.getInteger("begin") == mapped.site.begin);
            CHECK(position.getInteger("end") == mapped.site.end);
            CHECK(position.getInteger("file") == mapped.site.file.index);
            auto line = text.substr(begin, end - begin);
            CHECK(line.starts_with("  "));
            auto index = range.getInteger("origin").value();
            CHECK(uint64_t(index) < origins->size());
            auto &origin = *(*origins)[index].getAsObject();
            if (line.find(" add nsw i32 ") == line.npos)
                continue;
            auto file = origin.getInteger("file").value();
            CHECK(uint64_t(file) < files->size());
            CHECK((*files)[file].getAsString().value() == "arithmetic.huc0");
            auto lo = origin.getInteger("begin").value(), hi = origin.getInteger("end").value();
            CHECK(dependency.substr(lo, hi - lo) == "+");
            addition = true;
        }
        CHECK(addition);
        program.request.write_source_maps = false;
        auto no_map = program.compile();
        CHECK(!no_map.find(ArtifactKind::SourceMap));
        CHECK(test::read(*no_map.find(ArtifactKind::IR)) == text);
    }
}
} // namespace

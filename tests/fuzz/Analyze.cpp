#include "huc/analysis/Analysis.h"
#include "huc/front/Syntax.h"
#include <cstdlib>

// Keep arbitrary fuzzer text inside the HUC frontend. Header I/O and foreign
// preprocessing have separate, controlled integration fixtures.
extern "C" int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t length) {
    if (length > 65536)
        return 0;
    std::string source(reinterpret_cast<const char *>(bytes), length);
    huc::Sources files;
    auto id = files.add("fuzz.huc0", source);
    huc::syntax::Tree tree;
    huc::Diagnostics diags;
    auto file = huc::syntax::parse(tree, id, files, diags);
    if (file.module.empty())
        return 0;
    for (auto id : file.items) {
        auto kind = tree.decls[id].kind;
        if (kind == huc::syntax::Decl::Import || kind == huc::syntax::Decl::Foreign)
            return 0;
    }
    auto analysis =
        huc::huc0_analyze({.root = "fuzz.huc0", .overlays = {{"fuzz.huc0", std::move(source)}}});
    for (auto &d : analysis.diagnostics()) {
        if (d.message().empty())
            std::abort();
    }
    if (analysis.succeeded())
        (void)analysis.mir_dump();
    return 0;
}

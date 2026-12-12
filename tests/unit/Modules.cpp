#include "huc/front/Modules.h"
#include "support/Test.h"
using namespace huc;
namespace {
struct Load {
    syntax::Tree tree;
    Sources sources;
    Diagnostics diagnostics;
    front::Graph graph;
    explicit Load(Overlays fixtures)
        : sources(std::move(fixtures)),
          graph(front::load_modules(tree, sources, diagnostics, {.root = "root.huc0"})) {}
};
} // namespace
TEST(module_diamond) {
    Load w({{"root.huc0", "module root; import left as l; import right as _;"},
            {"left.huc0", "module left; pub import sub.common;"},
            {"right.huc0", "module right; import sub.common;"},
            {"sub/common.huc0", "module sub.common;"}});
    CHECK(!w.diagnostics.failed());
    auto &g = w.graph;
    CHECK(g.order.size() == 4);
    CHECK(g.modules[g.order.front()].name == "sub.common");
    auto &r = g.modules[g.root];
    CHECK(r.visible.contains("sub.common"));
    CHECK(r.aliases.at("l") == "left");
    CHECK(!r.aliases.contains("_"));
}
TEST(module_cycle) {
    Load w(
        {{"root.huc0", "module root; import next;"}, {"next.huc0", "module next; import root;"}});
    CHECK(w.diagnostics.failed());
    CHECK(w.diagnostics.all().front().id == D::err_import_cycle);
    CHECK(!w.diagnostics.all().front().notes.empty());
}
TEST(module_duplicate) {
    Load w(
        {{"root.huc0", "module root; import dep; import dep as x;"}, {"dep.huc0", "module dep;"}});
    CHECK(w.diagnostics.all().front().id == D::err_duplicate_import);
}
TEST(module_sections) {
    Load w({{"root.huc0", "module root; import dep; module other; module root;"},
            {"dep.huc0", "module dep; module other;"}});
    CHECK(w.diagnostics.error_count() == 1);
    CHECK(w.diagnostics.all().front().id == D::err_module_section);
}

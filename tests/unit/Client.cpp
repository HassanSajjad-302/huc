#include "huc/huc0/Compiler.h"
#include "support/Test.h"

using namespace huc;

TEST(public_client) {
    test::Directory temp;
    Huc0CompileRequest request;
    request.root = temp.path / "demo.huc0";
    request.output_directory = temp.path / "output";
    request.overlays[request.root] =
        "module demo; import lib; fn main()->i32{return lib::answer();}";
    request.overlays[temp.path / "lib.huc0"] = "module lib; pub fn answer()->i32{return 0;}";
    auto snapshot = huc0_analyze(request);
    CHECK(snapshot.succeeded());
    CHECK(snapshot.dependencies().modules.size() == 2);
    CHECK(!std::filesystem::exists(request.output_directory));
    request.emit_object = true;
    auto compiled = huc0_compile(request);
    CHECK(compiled.succeeded());
    CHECK(compiled.analysis.diagnostics().empty());
    CHECK(compiled.artifacts.size() == 3);
    CHECK(!compiled.find(ArtifactKind::Bitcode));
    CHECK(std::filesystem::exists(compiled.find(ArtifactKind::Object).value()));
    CHECK(compiled.analysis.hir_dump() == snapshot.hir_dump());
    CHECK(compiled.analysis.mir_dump() == snapshot.mir_dump());
}

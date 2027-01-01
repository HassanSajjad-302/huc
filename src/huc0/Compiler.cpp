#include "huc/huc0/Compiler.h"
#include "analysis/Session.h"
#include "common/Publish.h"
#include "huc0/CodeGen.h"
#include <algorithm>

namespace huc {
namespace fs = std::filesystem;
std::optional<fs::path> Huc0CompileResult::find(ArtifactKind kind) const {
    for (auto &a : artifacts)
        if (a.kind == kind)
            return a.path;
    return {};
}

Huc0CompileResult huc0_compile(const Huc0CompileRequest &req) {
    analysis::Session session(req, true, req.debug_info);
    auto &s = *session.state;
    auto &d = s.diagnostics;
    Huc0CompileResult result{Analysis(session.state), {}, session.foreign.options().settings};
    session.run(req);
    if (!result.succeeded())
        return result;
    backend::Options options{req.target,       session.foreign.options().optimization,
                             req.emit_bitcode, req.emit_object,
                             req.debug_info,   req.write_source_maps};
    backend::Output output;
    try {
        output = backend::generate(s.program, s.mir, session.foreign, s.sources, d, options);
    } catch (CompilerError &error) {
        session.describe(error);
        throw;
    }
    if (!result.succeeded())
        return result;
    if (req.cancellation.stop_requested()) {
        s.cancelled = true;
        return result;
    }
    auto module = s.program.graph.root_name;
    std::replace(module.begin(), module.end(), '.', '/');
    std::vector<PendingOutput> files;
    auto add = [&](ArtifactKind kind, const std::string &extension, std::string_view bytes) {
        files.push_back({{kind, req.output_directory / (module + extension)}, bytes});
    };
    add(ArtifactKind::IR, ".ll", output.ir);
    if (req.emit_bitcode)
        add(ArtifactKind::Bitcode, ".bc", output.bitcode);
    if (req.emit_object)
        add(ArtifactKind::Object, ".o", output.object);
    if (req.write_source_maps)
        add(ArtifactKind::SourceMap, ".huc.map", output.map);
    std::string record;
    if (req.write_dependency_record) {
        record = session.foreign.serialize();
        files.push_back({{ArtifactKind::DependencyRecord, *req.write_dependency_record}, record});
    }
    try {
        publish(files, result.artifacts, d, req.cancellation,
                [&](const auto &path) { return result.analysis.is_input(path); });
    } catch (const Cancelled &) {
        s.cancelled = true;
    }
    if (result.succeeded() && req.write_source_maps)
        result.instructions = InstructionMap(std::move(output.ranges));
    return result;
}
} // namespace huc

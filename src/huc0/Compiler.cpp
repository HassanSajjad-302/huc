#include "huc/huc0/Compiler.h"
#include "analysis/Session.h"
#include "huc0/CodeGen.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/raw_ostream.h"
#include <algorithm>
#include <set>

namespace huc {
namespace fs = std::filesystem;
std::optional<fs::path> Huc0CompileResult::find(ArtifactKind kind) const {
    for (auto &a : artifacts)
        if (a.kind == kind)
            return a.path;
    return {};
}

namespace {
struct PendingOutput {
    Artifact target;
    std::string_view bytes;
};

// Write all artifacts to sibling temporary files before publishing any.
// A source error, failed write or cancellation leaves existing files alone.
void publish(Huc0CompileResult &result, Analysis::State &state,
             std::span<const PendingOutput> files, std::stop_token cancellation) {
    std::set<fs::path> names;
    std::vector<llvm::sys::fs::TempFile> temporary;
    temporary.reserve(files.size());
    size_t done = 0;
    auto cleanup = llvm::scope_exit([&] {
        for (size_t i = done; i < temporary.size(); ++i)
            llvm::consumeError(temporary[i].discard());
    });
    auto fail = [&](const fs::path &path, std::string reason) {
        state.diagnostics.report(D::err_output, {}, {path.string(), std::move(reason)});
    };
    for (auto &file : files) {
        auto &path = file.target.path;
        if (result.analysis.is_input(path))
            return fail(path, "output would overwrite a source input");
        if (!names.insert(Sources::normalize(path)).second)
            return fail(path, "two compiler outputs have the same path");
        std::error_code ec;
        if (!path.parent_path().empty())
            fs::create_directories(path.parent_path(), ec);
        if (ec)
            return fail(path, ec.message());
        if (fs::exists(path, ec) && !fs::is_regular_file(path, ec))
            return fail(path, "expected a regular output file");
        if (ec)
            return fail(path, ec.message());
        auto tmp = llvm::sys::fs::TempFile::create(path.string() + ".tmp-%%%%%%");
        if (!tmp)
            return fail(path, llvm::toString(tmp.takeError()));
        temporary.push_back(std::move(*tmp));
        llvm::raw_fd_ostream stream(temporary.back().FD, false);
        stream.write(file.bytes.data(), file.bytes.size());
        stream.flush();
        if (stream.has_error()) {
            auto error = stream.error();
            stream.clear_error();
            return fail(path, error.message());
        }
    }
    if (cancellation.stop_requested()) {
        state.cancelled = true;
        return;
    }
    for (auto &file : files) {
        auto &target = file.target;
        if (auto error = temporary[done++].keep(target.path.string()))
            return fail(target.path, llvm::toString(std::move(error)));
        result.artifacts.push_back(target);
    }
}
} // namespace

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
    publish(result, s, files, req.cancellation);
    if (result.succeeded() && req.write_source_maps)
        result.instructions = InstructionMap(std::move(output.ranges));
    return result;
}
} // namespace huc

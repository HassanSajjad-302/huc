#pragma once
#include "huc/analysis/Analysis.h"
#include "huc/huc0/InstructionMap.h"

namespace huc {
struct Huc0CompileRequest : AnalysisRequest {
    std::filesystem::path output_directory;
    bool emit_bitcode = false, emit_object = false, debug_info = false, write_source_maps = true;
    std::optional<std::filesystem::path> write_dependency_record;
};
enum class ArtifactKind { IR, Bitcode, Object, SourceMap, DependencyRecord };
struct Artifact {
    ArtifactKind kind;
    std::filesystem::path path;
};
struct Huc0CompileResult {
    Analysis analysis;
    std::vector<Artifact> artifacts;
    CSettings c_settings;        // Effective values, including any restored sysroot.
    InstructionMap instructions; // Empty when source maps are disabled or compilation failed.
    bool succeeded() const { return analysis.succeeded(); }
    std::optional<std::filesystem::path> find(ArtifactKind kind) const;
};

[[nodiscard]] Huc0CompileResult huc0_compile(const Huc0CompileRequest &);
} // namespace huc

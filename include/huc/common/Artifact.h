#pragma once
#include <filesystem>

namespace huc {
enum class ArtifactKind { IR, Bitcode, Object, SourceMap, DependencyRecord, Huc0Source, OriginMap };
struct Artifact {
    ArtifactKind kind;
    std::filesystem::path path;
};
} // namespace huc

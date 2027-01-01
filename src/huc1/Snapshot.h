#pragma once
#include "huc1/Output.h"
#include <mutex>

namespace huc {
struct Huc1ExpandResult::State {
    Sources sources;
    Diagnostics diagnostics;
    uint64_t revision;
    bool cancelled = false;
    DependencyGraph dependencies;
    Table<StageSymbolId, StageSymbol> symbols;
    Specializations specializations;
    std::vector<CompilerVariable> globals;
    std::vector<Artifact> artifacts;
    stage::Text output;
    std::optional<Analysis> generated;
    FileId generated_file;
    std::map<std::string, std::string> display_names;
    std::string present(std::string text) const;
    struct Index;
    mutable std::once_flag build;
    mutable std::shared_ptr<const Index> index;
    const Index &queries() const;
    explicit State(const Huc1ExpandRequest &r)
        : sources(r.overlays), diagnostics(r.warnings), revision(r.revision) {}
};
} // namespace huc

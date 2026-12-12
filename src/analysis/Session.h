#pragma once
#include "huc/analysis/Analysis.h"
#include "huc/front/Mir.h"

namespace huc {
struct Analysis::State {
    Sources sources;
    Diagnostics diagnostics;
    front::Program program;
    mir::Unit mir;
    DependencyGraph dependencies;
    uint64_t revision;
    bool cancelled = false;
    struct Occurrence {
        front::SymbolId symbol;
        front::TypeId type;
    };
    struct TypedSpan {
        Span span;
        front::TypeId type;
        uint32_t prefix_end = 0;
    };
    std::map<Span, Occurrence> names;
    std::vector<std::vector<Span>> uses;
    std::map<FileId, std::vector<TypedSpan>> types;
    void index(const AnalysisRequest &, const foreign::Session &);
    explicit State(const AnalysisRequest &r)
        : sources(r.overlays), diagnostics(r.warnings), revision(r.revision) {}
    const Occurrence *resolve(FileId, uint32_t offset) const;
};
namespace analysis {
// A session owns all target-specific resources until emission finishes.
// An Analysis only retains the front-end information after the session dies.
struct Session {
    std::shared_ptr<Analysis::State> state;
    foreign::Session foreign;
    Session(const AnalysisRequest &, bool emit, bool debug);
    void run(const AnalysisRequest &);
    void describe(CompilerError &) const;
};
} // namespace analysis
} // namespace huc

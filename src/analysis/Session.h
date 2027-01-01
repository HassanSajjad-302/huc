#pragma once
#include "common/SpanIndex.h"
#include "huc/analysis/Analysis.h"
#include "huc/front/Check.h"
#include "huc/front/Mir.h"
#include <mutex>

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
        Span span;
        bool declaration;
    };
    struct QueryIndex {
        QueryIndex(const front::Program &, const mir::Unit &);
        std::map<Span, Occurrence> names;
        std::vector<std::vector<Span>> uses;
        SpanIndex<front::TypeId> types;
        SpanIndex<size_t> functions;
    };
    const QueryIndex &queries() const;

    front::TypeId type_at(FileId, uint32_t) const;
    SymbolInfo describe(const Occurrence &) const;
    void collect_dependencies(const AnalysisRequest &, const foreign::Session &);
    explicit State(const AnalysisRequest &r)
        : sources(r.overlays), diagnostics(r.warnings), revision(r.revision) {}
    const Occurrence *resolve(FileId, uint32_t offset) const;

  private:
    mutable std::once_flag indexed;
    mutable std::optional<QueryIndex> index;
};
namespace analysis {
// A session owns all target-specific resources until emission finishes.
// An Analysis only retains the front-end information after the session dies.
struct Session {
    std::shared_ptr<Analysis::State> state;
    foreign::Session foreign;
    Session(const AnalysisRequest &, bool emit, bool debug);
    void run(const AnalysisRequest &, front::CheckOptions = {});
    void describe(CompilerError &) const;
};
} // namespace analysis
} // namespace huc

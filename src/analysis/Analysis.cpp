#include "analysis/Session.h"
#include "front/diagnostics/Warnings.h"
#include "huc/front/Check.h"
#include <algorithm>

namespace huc {
namespace analysis {
Session::Session(const AnalysisRequest &r, bool emit, bool debug)
    : state(std::make_shared<Analysis::State>(r)),
      foreign(state->sources, state->diagnostics,
              foreign::configuration(r, state->diagnostics, emit, debug)) {
}
void Session::run(const AnalysisRequest &r) {
    auto &d = state->diagnostics;
    auto &p = state->program;
    if (d.stopped())
        return;
    if (r.target.triple != "x86_64-unknown-linux-gnu" && r.target.triple != "x86_64-pc-linux-gnu") {
        d.report(D::err_unsupported, {}, {r.target.triple, "the x86-64 Linux compiler"});
        return;
    }
    try {
        poll(r.cancellation);
        front::check(p, state->sources, d, foreign, r);
        state->index(r, foreign);
        if (!d.stopped())
            foreign.validate();
        state->mir = mir::lower(p, state->sources, d, r.cancellation);
        for (size_t i = 0; i < state->mir.bodies.size(); ++i) {
            auto &body = state->mir.bodies[i];
            if (body.symbol)
                state->functions.add(body.span, i);
        }
        state->functions.finish(r.cancellation);
        front::warnings(p, state->mir, state->sources, d);
    } catch (CompilerError &error) {
        describe(error);
        throw;
    } catch (const Cancelled &) {
        state->cancelled = true;
    }
}
void Session::describe(CompilerError &error) const {
    const auto &program = state->program;
    // The failure may be in a member inside a larger declaration. Report
    // the narrowest enclosing item, independent of the pass that failed.
    Span best;
    std::string_view item = program.graph.root_name;
    for (auto &s : program.symbols) {
        if (!s.definition || s.tracked())
            continue;
        auto span = program.tree.decls[s.definition].span;
        if (span.file != error.where.file || span.begin > error.where.begin ||
            span.end < error.where.end)
            continue;
        if (!best || span.end - span.begin < best.end - best.begin) {
            best = span;
            item = s.qualified;
        }
    }
    error.describe(state->sources, item, best);
}
} // namespace analysis

Analysis huc0_analyze(const AnalysisRequest &req) {
    analysis::Session session(req, false, false);
    session.run(req);
    return Analysis(session.state);
}

Analysis::Analysis(std::shared_ptr<const State> s) : state_(std::move(s)) {
}
uint64_t Analysis::revision() const {
    return state_->revision;
}
const Sources &Analysis::sources() const {
    return state_->sources;
}
const std::vector<Diagnostic> &Analysis::diagnostics() const {
    return state_->diagnostics.all();
}
const DependencyGraph &Analysis::dependencies() const {
    return state_->dependencies;
}
bool Analysis::is_input(const std::filesystem::path &path) const {
    if (sources().find(path))
        return true;
    auto key = Sources::normalize(path);
    auto &files = dependencies().c_files;
    return std::any_of(files.begin(), files.end(),
                       [&](auto &input) { return Sources::normalize(input.path) == key; });
}
bool Analysis::succeeded() const {
    return !state_->diagnostics.failed() && !state_->cancelled;
}
bool Analysis::cancelled() const {
    return state_->cancelled;
}

std::string Analysis::syntax_dump() const {
    auto &p = state_->program;
    std::string text;
    for (auto id : p.graph.order)
        text += syntax::dump(p.tree, p.graph.modules[id].syntax);
    return text;
}
std::string Analysis::hir_dump() const {
    return state_->program.dump_hir();
}
std::string Analysis::mir_dump() const {
    return state_->mir.dump(state_->program);
}
} // namespace huc

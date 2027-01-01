#include "analysis/Session.h"
#include "common/Publish.h"
#include "huc1/Snapshot.h"
#include <algorithm>

namespace huc {
namespace {
using State = Huc1ExpandResult::State;
void transfer(Diagnostics &dest, Diagnostic diag) {
    std::vector<std::string> fields;
    for (auto &a : diag.arguments)
        fields.push_back(a.value);
    auto &out = dest.report(diag.id, diag.span, std::move(fields));
    out.detail = std::move(diag.detail);
    out.notes = std::move(diag.notes);
}

void absorb(State &state, const Diagnostics &from) {
    auto &diag = state.diagnostics;
    for (auto &d : from.all()) {
        auto result = state.output.remap(d, state.sources);
        if (result.id != D::err_user)
            for (auto &a : result.arguments)
                a.value = state.present(a.value);
        result.detail = state.present(std::move(result.detail));
        for (auto &note : result.notes) {
            for (auto &a : note.arguments)
                a.value = state.present(a.value);
            note.detail = state.present(std::move(note.detail));
        }
        transfer(diag, std::move(result));
        if (diag.stopped())
            break;
    }
}

std::string validate(const Huc1ExpandRequest &request, State &state,
                     const std::filesystem::path &path, const foreign::Record &units) {
    AnalysisRequest final;
    final.root = path;
    final.target = request.target;
    final.optimization = request.optimization;
    final.c_settings = request.c_settings;
    final.cancellation = request.cancellation;
    final.revision = request.revision;
    final.require_entry = request.require_entry;
    final.warnings = request.warnings;
    final.overlays.emplace(path, state.output.bytes);
    analysis::Session check(final, false, false);
    check.run(final, {syntax::Language::Huc0, false, nullptr, &units});
    if (check.state->cancelled)
        throw Cancelled{};
    state.generated.emplace(check.state);
    state.generated_file = check.state->sources.find(path).value_or(FileId{});
    state.output.file = state.generated_file;
    state.dependencies.c_files = check.state->dependencies.c_files;
    absorb(state, check.state->diagnostics);
    if (state.diagnostics.failed() || request.output_directory.empty())
        return {};
    return check.foreign.serialize();
}

void finish(const Huc1ExpandRequest &request, State &state, const stage::PrintedProgram &program) {
    auto path = program.module;
    std::replace(path.begin(), path.end(), '.', '/');
    auto output_path = request.output_directory / (path + ".huc0");
    auto record = validate(request, state, output_path, program.units);
    if (state.diagnostics.failed() || request.output_directory.empty())
        return;

    std::string origins;
    std::vector<PendingOutput> files = {
        {{ArtifactKind::Huc0Source, output_path}, state.output.bytes}};
    auto map = output_path, dep = output_path;
    map += ".map";
    dep += ".deps.json";
    if (request.write_source_maps) {
        origins = state.output.serialize(state.sources, program.module, state.specializations,
                                         state.symbols);
        files.push_back({{ArtifactKind::OriginMap, map}, origins});
    }
    files.push_back({{ArtifactKind::DependencyRecord, dep}, record});
    publish(files, state.artifacts, state.diagnostics, request.cancellation, [&](const auto &name) {
        if (state.sources.find(name))
            return true;
        auto path = Sources::normalize(name);
        return std::any_of(state.dependencies.c_files.begin(), state.dependencies.c_files.end(),
                           [&](auto &f) { return Sources::normalize(f.path) == path; });
    });
}

} // namespace

Huc1ExpandResult huc1_expand(const Huc1ExpandRequest &req) {
    auto state = std::make_shared<Huc1ExpandResult::State>(req);
    try {
        if (auto program = stage::prepare(req, *state)) {
            finish(req, *state, *program);
            if (req.observe && state->diagnostics.stopped()) {
                auto at = state->diagnostics.all().back().span;
                CompilerStateView view{
                    req.revision, program->module, program->instructions, program->allocated,
                    {},           state->symbols,  state->specializations};
                poll(req.cancellation);
                req.observe({StageStop::Kind::Error,
                             at,
                             state->sources,
                             {},
                             state->globals,
                             state->output.bytes,
                             view,
                             program->sequence + 1,
                             {},
                             state->output.ranges});
                poll(req.cancellation);
            }
        }
    } catch (const Cancelled &) {
        state->cancelled = true;
    }
    return Huc1ExpandResult(std::move(state));
}
} // namespace huc

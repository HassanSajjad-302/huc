#include "analysis/Session.h"
#include "common/Publish.h"
#include "huc1/Workspace.h"
#include <algorithm>

namespace huc::stage {
namespace {
void transfer(Diagnostics &dest, Diagnostic diag) {
    std::vector<std::string> fields;
    for (auto &a : diag.arguments)
        fields.push_back(a.value);
    auto &out = dest.report(diag.id, diag.span, std::move(fields));
    out.detail = std::move(diag.detail);
    out.notes = std::move(diag.notes);
}
} // namespace
std::string type_name(const front::Program &p, front::TypeId id, const TypeNames *aliases) {
    if (aliases)
        if (auto found = aliases->find(id); found != aliases->end())
            return found->second;
    auto &t = p.types[id];
    if (t.declaration && !t.foreign &&
        (t.kind == front::Kind::Enum || t.kind == front::Kind::Record))
        return qualifier(p.symbols[t.declaration].qualified);
    if (t.pointer() || t.kind == front::Kind::Array) {
        auto inner = type_name(p, t.element, aliases);
        auto base = t.element;
        while (p.types[base].kind == front::Kind::Array)
            base = p.types[base].element;
        if (p.types[t.element].callable() || (t.pointer() && p.types[base].writable))
            inner = "(" + inner + ")";
        return (t.writable ? "mut " : "") + inner +
               (t.pointer() ? "*" : "[" + std::to_string(t.count) + "]");
    }
    if (t.callable()) {
        auto &sig = t.signature;
        std::string text = sig.calling == front::Convention::C      ? "fn [callconv(c)]("
                           : sig.calling == front::Convention::Slot ? "fn [virtual]("
                                                                    : "fn(";
        for (size_t i = 0; i < sig.parameters.size(); ++i) {
            if (i)
                text += ", ";
            text += type_name(p, sig.parameters[i], aliases);
        }
        return text + ") -> " + type_name(p, sig.result, aliases);
    }
    return t.name;
}
Session::Session(const Huc1ExpandRequest &r, State &s)
    : request(r), state(s), sources(s.sources), diag(s.diagnostics) {
}
Session::~Session() = default;
void Session::stop(StageStop::Kind kind, Span site, OriginId origin) {
    poll(request.cancellation);
    if (!request.observe)
        return;
    std::vector<CompilerVariable> active;
    for (auto &[n, v] : globals)
        active.push_back(inspect(*v, n));
    std::vector<PendingDefinition> pending;
    for (auto &entry : queue) {
        if (auto task = std::get_if<Pending>(&entry))
            pending.push_back(
                {task->source->name.text, task->source->name.site, task->request.site});
        else {
            auto &item = methods.at(std::get<uint32_t>(entry) - 1);
            auto &name = item.source[item.head];
            auto &ctx = item.context;
            pending.push_back({state.present(ctx.owner + "::" + name.text), name.site,
                               ctx.origin ? sources.origins[ctx.origin].site : Span{}});
        }
    }
    auto module = state_owner ? state_owner : current;
    auto name = module ? std::string_view(inputs.modules[module].name) : std::string_view{};
    if (!origin && !frames.empty())
        origin = frames.back().origin;
    CompilerStateView view{request.revision, name,          execution.steps,      allocated,
                           pending,          state.symbols, state.specializations};
    request.observe({kind, site, sources, frames, active, state.output.bytes, view, ++sequence,
                     origin, state.output.ranges});
    poll(request.cancellation);
}
bool Session::step(Span s) {
    if (diag.stopped())
        return false;
    poll(request.cancellation);
    if (!evaluating)
        return true;
    if (execution.steps >= request.limits.instructions) {
        diag.report(D::err_eval_limit, s,
                    {"instruction", std::to_string(request.limits.instructions)});
        return false;
    }
    ++execution.steps;
    return true;
}
void Session::enter(CompilerFrame::Kind k, std::string name, Span s, Span definition,
                    OriginId origin, const std::vector<Bound> &bindings) {
    auto &frame = frames.emplace_back(CompilerFrame{k,
                                                    state.present(std::move(name)),
                                                    s,
                                                    {},
                                                    CompilerFrameId{next_frame++},
                                                    definition ? definition : s,
                                                    origin});
    for (auto &b : bindings)
        frame.variables.push_back(inspect(*b));
    stop(StageStop::Kind::Enter, s, origin);
}
void Session::leave(Span s) {
    if (!diag.stopped())
        stop(StageStop::Kind::Leave, s);
    frames.pop_back();
}
StageSymbolId Session::declare(StageSymbol::Kind k, const Token &t, std::string type) {
    auto key = std::tuple{t.site, k, t.text, type};
    if (auto it = declarations.find(key); it != declarations.end())
        return it->second;
    auto q = t.text;
    if (t.site && k != StageSymbol::Kind::Module) {
        auto path = sources[t.site.file].logical_name;
        if (path.ends_with(".huc1"))
            path.resize(path.size() - 5);
        std::replace(path.begin(), path.end(), '/', '.');
        q = path + "::" + q;
    }
    auto id =
        state.symbols.add({k, t.text, std::move(type), t.site, {}, std::move(q), t.origin, {}});
    declarations.emplace(std::move(key), id);
    return id;
}
Diagnostic &Session::unsupported(const Token &t, std::string feature) {
    return diag.report(D::err_unsupported, t.site,
                       {feature.empty() ? t.text : feature, "this HUC1 staging subset"});
}
Diagnostic &Session::expected(Span site, std::string what, std::string token) {
    return diag.report(D::err_expected, site, {std::move(what), std::move(token)});
}
Diagnostic &Session::expected(View words, size_t pos, std::string what) {
    if (pos >= words.size())
        return expected(words.empty() ? Span{} : words.back().site, std::move(what));
    auto &at = words[pos];
    return expected(at.site, std::move(what), "'" + at.text + "'");
}
void Session::absorb(const Text &text, const Diagnostics &from) {
    for (auto &d : from.all()) {
        auto result = text.remap(d, sources);
        if (result.id != D::err_user)
            for (auto &a : result.arguments)
                a.value = state.present(a.value);
        for (auto &note : result.notes)
            for (auto &a : note.arguments)
                a.value = state.present(a.value);
        transfer(diag, std::move(result));
        if (diag.stopped())
            break;
    }
}
AnalysisRequest Session::analysis_request(const Text &text, bool complete) const {
    AnalysisRequest r;
    r.root = output_path;
    r.target = request.target;
    r.optimization = request.optimization;
    r.c_settings = request.c_settings;
    r.cancellation = request.cancellation;
    r.revision = request.revision;
    r.require_entry = complete && request.require_entry;
    r.overlays.emplace(r.root, text.bytes);
    if (complete)
        r.warnings = request.warnings;
    return r;
}

void Session::merge(const Bindings &saved, const Heap &allocations) {
    // Merge by declaration identity. Refresh all compiler pointers that
    // refer to a replaced object, including pointers from an earlier import.
    std::map<interp::Object *, std::shared_ptr<interp::Object>> copies;
    std::vector<std::shared_ptr<interp::Object>> replaced;
    for (auto &[id, value] : allocations) {
        auto next = std::make_shared<interp::Object>(*value);
        copies[value.get()] = next;
        if (auto old = heap.find(id); old != heap.end()) {
            copies[old->second.get()] = next;
            replaced.push_back(old->second);
        }
        heap[id] = next;
    }
    for (auto &[key, value] : saved) {
        auto b = std::make_shared<Binding>(*value);
        if (value->storage) {
            b->storage = std::make_shared<interp::Object>(*value->storage);
            copies[value->storage.get()] = b->storage;
        } else
            b->storage = std::make_shared<interp::Object>(
                interp::Object{b->value, b->writable, true, b->site});
        if (auto old = globals.find(key); old != globals.end() && old->second->storage) {
            copies[old->second->storage.get()] = b->storage;
            replaced.push_back(old->second->storage);
        }
        globals[key] = std::move(b);
    }
    auto rebind = [&](interp::Value &value) {
        for (auto &[offset, ptr] : value.pointers) {
            auto target = ptr.object.lock();
            if (target && copies.contains(target.get()))
                ptr.object = copies.at(target.get());
        }
    };
    allocated = 0;
    for (auto &[id, obj] : heap) {
        rebind(obj->value);
        allocated += obj->value.bytes.size();
    }
    for (auto &[key, b] : globals) {
        rebind(b->storage->value);
        b->value = b->storage->value;
        for (auto &[id, prior] : compiler_storage)
            if (prior->id == b->id)
                prior = b;
    }
}

void Session::run() {
    inputs = load(request, state);
    if (diag.stopped() || !inputs.root)
        return;
    auto &root = inputs.modules[inputs.root];
    auto path = root.name;
    std::replace(path.begin(), path.end(), '.', '/');
    output_path = request.output_directory / (path + ".huc0");
    current = inputs.root;
    workspace = std::make_unique<Workspace>(*this);
    workspace->initialize();
    if (diag.stopped())
        return;
    append(program, root.header);
    workspace->sync();
    for (auto id : inputs.order) {
        auto &m = inputs.modules[id];
        declare(StageSymbol::Kind::Module, m.header[1]);
        globals.clear();
        heap.clear();
        allocated = 0;
        borrowed.clear();
        foreign::Dependency dep{m.name, sources[m.file].path.parent_path()};
        for (auto &edge : m.imports) {
            auto &other = inputs.modules[edge.module];
            if (!edge.compiler_only && !other.standard)
                dep.imports.push_back({other.name, edge.exported});
            merge(other.saved, other.allocations);
        }
        if (m.standard) {
            index_library(m);
            if (diag.stopped())
                return;
            continue;
        }
        if (current != id) {
            append(program, m.header);
            current = id;
        }
        if (m.runtime)
            units.units.push_back(std::move(dep));
        enter(CompilerFrame::Kind::Module, m.name, m.header.front().site);
        Context context{id};
        index(m);
        workspace->sync();
        prepare(m.items, context, program);
        drain();
        if (!diag.stopped())
            check_patterns(id);
        workspace->sync();
        if (diag.stopped())
            return;
        m.saved = globals;
        m.allocations = heap;
        leave(m.header.front().site);
    }
    for (auto &[n, v] : globals)
        state.globals.push_back(inspect(*v, n));
    cleanup_modules();
    if (!diag.stopped())
        finish();
}

void Session::finish() {
    workspace->print_program();
    if (diag.stopped())
        return;
    // HUC0 receives only the text and C dependency topology. In particular
    // it has no access to HUC1 bindings, tables or type-inference hooks.
    auto final = analysis_request(state.output, true);
    analysis::Session check(final, false, false);
    check.run(final, {syntax::Language::Huc0, false, nullptr, &units});
    if (check.state->cancelled)
        throw Cancelled{};
    state.generated.emplace(check.state);
    state.generated_file = check.state->sources.find(final.root).value_or(FileId{});
    state.output.file = state.generated_file;
    state.dependencies.c_files = check.state->dependencies.c_files;
    absorb(state.output, check.state->diagnostics);
    if (diag.failed() || request.output_directory.empty())
        return;

    std::string origins, record = check.foreign.serialize();
    std::vector<PendingOutput> files = {
        {{ArtifactKind::Huc0Source, output_path}, state.output.bytes}};
    auto map = output_path, dep = output_path;
    map += ".map";
    dep += ".deps.json";
    if (request.write_source_maps) {
        origins = state.output.serialize(sources, inputs.modules[inputs.root].name,
                                         state.specializations, state.symbols);
        files.push_back({{ArtifactKind::OriginMap, map}, origins});
    }
    files.push_back({{ArtifactKind::DependencyRecord, dep}, record});
    publish(files, state.artifacts, diag, request.cancellation, [&](const auto &name) {
        if (sources.find(name))
            return true;
        auto path = Sources::normalize(name);
        return std::any_of(state.dependencies.c_files.begin(), state.dependencies.c_files.end(),
                           [&](auto &f) { return Sources::normalize(f.path) == path; });
    });
}
} // namespace huc::stage

namespace huc {
Huc1ExpandResult huc1_expand(const Huc1ExpandRequest &req) {
    auto state = std::make_shared<Huc1ExpandResult::State>(req);
    try {
        stage::Session s(req, *state);
        poll(req.cancellation);
        if (req.dependency_record)
            state->diagnostics.report(D::err_unsupported, {},
                                      {"an input dependency record", "HUC1 staging"});
        else
            s.run();
        if (state->diagnostics.stopped())
            s.stop(StageStop::Kind::Error, state->diagnostics.all().back().span);
    } catch (const Cancelled &) {
        state->cancelled = true;
    }
    return Huc1ExpandResult(std::move(state));
}
} // namespace huc

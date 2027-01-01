#include "huc1/Workspace.h"
#include <algorithm>

namespace huc::stage {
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
    for (auto &frame : frames)
        for (auto &local : frame.variables) {
            if (!local.object)
                continue;
            if (auto it = roots.find(local.object); it != roots.end())
                if (auto b = it->second.lock())
                    local = inspect(*b, local.name);
        }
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
// A bracket has no partner. The indentation often shows which one it really is: a closing
// bracket that begins its line stands where the line of its opener begins.
void Session::unclosed(std::string construct, Span site, View v, size_t open) {
    auto &e = diag.report(D::err_deferred_delimiter, site, {std::move(construct)});
    auto note = [&](const Token &t, std::string detail) {
        e.note(D::note_source, t.site);
        e.notes.back().detail = "'" + t.text + "' " + detail;
    };
    // The blanks in front of a line, and whether the token comes right after them.
    auto indent = [&](const Token &t) {
        auto &file = sources[t.site.file];
        auto place = file.locate(t.site.begin);
        auto blanks = file.line(place.line).find_first_not_of(" \t");
        return std::pair{blanks, blanks + 1 == place.column};
    };
    std::vector<size_t> openers;
    for (size_t i = open; i < v.size(); ++i) {
        auto &t = v[i];
        if (t == "(" || t == "[" || t == "{") {
            openers.push_back(i);
            continue;
        }
        if (t != ")" && t != "]" && t != "}")
            continue;
        if (openers.empty())
            break;
        auto &opener = v[openers.back()];
        openers.pop_back();
        bool fits = t == (opener == "(" ? ")" : opener == "[" ? "]" : "}");
        if (fits && t.site && opener.site) {
            auto [column, first] = indent(t);
            fits = !first || column == indent(opener).first;
        }
        if (!fits) {
            note(opener, "is still open");
            note(t, "comes before its end");
            return;
        }
    }
    note(v[open], "has no end");
}

// Leads from a message in a generic body back to everyone who asked for it.
void Session::explain_origin(Diagnostic &e, OriginId origin) const {
    for (auto id : sources.trace(origin)) {
        auto &o = sources.origins[id];
        e.note(D::note_source, o.site);
        e.notes.back().detail = o.description;
    }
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
        if (auto source = value->storage()) {
            auto clone = std::make_shared<interp::Object>(*source);
            copies[source.get()] = clone;
            b->data = std::move(clone);
        } else
            b->ensure_storage();
        if (auto old = globals.find(key); old != globals.end())
            if (auto prior = old->second->storage()) {
                copies[prior.get()] = b->storage();
                replaced.push_back(std::move(prior));
            }
        globals[key] = std::move(b);
    }
    auto rebind = [&](interp::Value &value) {
        for (auto &[offset, ptr] : value.pointers) {
            auto target = ptr->object.lock();
            if (target && copies.contains(target.get()))
                ptr = ptr->to(copies.at(target.get()));
        }
    };
    for (auto &[id, obj] : heap)
        rebind(obj->value);
    for (auto &[key, b] : globals) {
        rebind(b->storage()->value);
        for (auto &[id, prior] : compiler_storage)
            if (prior->id == b->id)
                prior = b;
    }
    discard(replaced);
    allocated = 0;
    for (auto &[id, obj] : heap)
        allocated += obj->value.bytes.size();
}

void Session::run() {
    inputs = load(request, state);
    if (diag.stopped() || !inputs.root)
        return;
    auto &root = inputs.modules[inputs.root];
    current = inputs.root;
    workspace = std::make_unique<Workspace>(*this);
    workspace->initialize();
    if (diag.stopped())
        return;
    append(program_tokens, root.header);
    workspace->sync();
    for (auto id : inputs.order) {
        auto &m = inputs.modules[id];
        declare(StageSymbol::Kind::Module, m.header[1]);
        globals.clear();
        heap.clear();
        allocated = 0;
        inherited = next_allocation;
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
            append(program_tokens, m.header);
            current = id;
        }
        if (m.runtime)
            units.units.push_back(std::move(dep));
        enter(CompilerFrame::Kind::Module, m.name, m.header.front().site);
        Context context{id};
        index(m);
        workspace->sync();
        prepare(m.items, context, program_tokens);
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
        workspace->print_program();
}

// No preparation objects survive into the independent HUC0 analysis.
// Keep the final observer counters for diagnostics from that pass.
std::optional<PrintedProgram> prepare(const Huc1ExpandRequest &request,
                                      Huc1ExpandResult::State &state) {
    Session session(request, state);
    poll(request.cancellation);
    if (request.dependency_record)
        state.diagnostics.report(D::err_unsupported, {},
                                 {"an input dependency record", "HUC1 staging"});
    else
        session.run();
    if (state.diagnostics.stopped()) {
        session.stop(StageStop::Kind::Error, state.diagnostics.all().back().span);
        return {};
    }
    auto &m = session.inputs.modules[session.inputs.root];
    return PrintedProgram{m.name, std::move(session.units), session.sequence,
                          session.execution.steps, session.allocated};
}
} // namespace huc::stage

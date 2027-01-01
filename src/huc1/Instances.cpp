#include "huc1/Workspace.h"
#include "llvm/ADT/ScopeExit.h"
#include <algorithm>

namespace huc::stage {
namespace {
using Form = Binding::Form;
std::string describe(const Binding &b) {
    if (b.form == Form::Type)
        return b.type;
    if (!b.value_key.empty())
        return b.value_key;
    if (auto text = literal(b); !text.empty())
        return b.read().address().kind == interp::Pointer::Kind::Function ? b.type + "=" + text
                                                                          : text;
    // Aggregate values have a type and a target representation but need
    // not have a source literal. Pointer-bearing data is rejected earlier.
    static constexpr char hex[] = "0123456789abcdef";
    std::string repr = b.type + "{";
    for (auto byte : b.read().bytes) {
        repr += hex[byte >> 4];
        repr += hex[byte & 15];
    }
    for (auto &[at, pointer] : b.read().pointers)
        repr += "," + std::to_string(at) + "=" + pointer->text;
    return repr + "}";
}
std::string list_text(const std::vector<Binding> &args) {
    std::string text = "<";
    for (auto &a : args) {
        if (text.size() > 1)
            text += ", ";
        text += describe(a);
    }
    return text + ">";
}
// A generated forward carries the calling convention and exported name.
// Parameter and body attributes remain on the definition.
Tokens forward_signature(View header) {
    auto first = at(header, 0, "pub") ? 2u : 1u;
    Tokens out;
    append(out, header.first(first));
    if (at(header, first, "[")) {
        auto close = matching(header, first);
        if (close == header.size())
            return Tokens(header.begin(), header.end());
        for (auto part : split(header.subspan(first + 1, close - first - 1), true)) {
            if (!at(part, 0, "callconv") && !at(part, 0, "export"))
                continue;
            out.push_back(out.size() == first ? header[first] : generated(part[0], ","));
            append(out, part);
        }
        if (out.size() > first)
            out.push_back(header[close]);
        first = close + 1;
    }
    for (auto i = first; i < header.size(); ++i) {
        if (at(header, i, "[") && i && (at(header, i - 1, "(") || at(header, i - 1, ","))) {
            i = matching(header, i);
            continue;
        }
        out.push_back(header[i]);
    }
    return out;
}
constexpr std::string_view compiler_key = "#compiler";
std::string instance_name(const Definition &def, std::string_view key) {
    return "__huc_" + def.name.text + "_" + foreign::Session::digest(key).substr(0, 16);
}
std::vector<std::string> destination_types(std::string_view s) {
    auto end = s.rfind(")->");
    if (end == s.npos || !s.starts_with("fn("))
        return {};
    return components(s.substr(3, end - 3));
}
std::string pointer(std::string t, bool writable) {
    if (t.starts_with("mut ") || t.starts_with("fn("))
        t = "(" + t + ")";
    return (writable ? "mut " : "") + t + "*";
}
} // namespace

// A function has one semantic target but the printed program and an
// evaluation need different bodies. Naming a specialization in the
// compiler alone must not enqueue its program body.
std::string Session::program_function(front::SymbolId id, const Token &site, std::string reason) {
    auto &task = deferred.at(id);
    if (!task.printed) {
        auto &def = *task.source;
        auto &selected = instances.at(workspace->program.symbols[id].name);
        Context printed = task.context;
        printed.compiler_body = false;
        printed.destination = selected.signature();
        printed.origin = sources.origins.add({site.site, site.origin, reason + def.name.text});
        if (auto it = state.specializations.find(task.context.origin);
            it != state.specializations.end())
            state.specializations[printed.origin] = it->second;
        std::vector<Operand> no_args;
        Tokens name;
        instantiate(def, printed, selected.arguments, no_args, false, name, site);
        task.printed = true;
    }
    return program_name(task);
}

std::string Session::program_name(const Pending &task) const {
    std::string_view key = *task.key;
    return instance_name(*task.source, key.substr(0, key.size() - compiler_key.size()));
}

// A description shows the names of the program, but asks for no body.
Tokens Session::described(View v) const {
    Tokens out(v.begin(), v.end());
    for (auto &t : out)
        if (t.callee)
            t.rename(program_name(deferred.at(t.callee)));
    return out;
}

// A family of another module must be imported and public. A method has the
// access of its type, and then the name is the one of the type.
bool Session::visible(const Definition &family, const Context &ctx, const Token &name) {
    auto &owner = inputs.modules[family.module];
    if (owner.id == ctx.source())
        return true;
    if (!inputs.modules[ctx.source()].visible.contains(owner.name))
        diag.report(D::err_module_hidden, name.site, {owner.name});
    else if (!(family.owner.empty() ? family.published : owner.declarations.at(family.owner)))
        diag.report(D::err_private_name, name.site, {name.text, owner.name});
    return !diag.stopped();
}

size_t Session::resolve(View v, Context &ctx, Tokens &out, Binding *fragment,
                        const Reference *member, BuilderCall *nested) {
    bool builder = fragment || nested;
    if (v.empty() || (!member && ctx.local_at(v)))
        return 0;
    auto &caller = inputs.modules[ctx.source()];
    if (!member && v.front() == "std" && at(v, 1, "::") && caller.name != "std" &&
        !caller.visible.contains("std")) {
        diag.report(D::err_module_hidden, v.front().site, {"std"});
        return 1;
    }
    auto ref = member ? *member : reference(ctx, v);
    auto it = groups.find((builder ? "#" : "") + ref.key);
    if (it == groups.end() || it->second.definitions.empty())
        return 0;
    auto &g = it->second;
    auto &primary = g.definitions.front();
    auto &m = inputs.modules[ref.module];
    auto token = v[ref.offset];
    if (!token.origin)
        token.origin = ctx.origin;
    // The requester of a family has already found it by name.
    if (!member && !ref.supplied && ref.module != ctx.source()) {
        if (!visible(primary, ctx, primary.owner.empty() ? token : v[ref.offset - 2]))
            return 1;
        if (!builder && !caller.visible.at(m.name) && !ctx.evaluating && !ctx.compiler_body &&
            !ctx.operand) {
            diag.report(D::err_phase_import, token.site, {m.name, "program code"});
            return 1;
        }
    }
    auto i = ref.offset + 1;
    bool angles = at(v, i, "<") && primary.generic;
    if (!angles && primary.generic && primary.kind != "fn" && primary.kind != "method" &&
        !builder) {
        auto binder =
            primary.binders.empty() ? std::string("<>") : primary.binders.front().name.text;
        diag.report(D::err_binder_deduction, token.site, {binder, token.text})
            .note(D::note_declaration, primary.name.site, {token.text})
            .explain("supply the angle list after '" + token.text + "'");
        return 1;
    }
    bool compiler_call = (ctx.compiler_body || ctx.evaluating) && at(v, i, "(");
    if (primary.order > ctx.visibility && primary.owner.empty() && !primary.generic &&
        !m.standard && !m.overloaded.contains(token.text) &&
        (!ctx.additions || !ctx.additions->contains(primary.order))) {
        diag.report(D::err_unknown_name, token.site, {token.text});
        return 1;
    }
    bool overloaded = primary.kind == "method" || m.overloaded.contains(token.text);
    if (!primary.generic && !overloaded && !compiler_call)
        return 0;
    if (expanding >= request.limits.specialization_depth || expanding >= 160) {
        diag.report(D::err_eval_limit, token.site,
                    {"specialization depth",
                     std::to_string(std::min(160u, request.limits.specialization_depth))});
        return 1;
    }
    ++expanding;
    auto done = llvm::scope_exit([&] { --expanding; });
    std::vector<Binding> written;
    if (angles) {
        auto end = matching(v, i);
        if (end == v.size()) {
            expected(token.site, "'>'");
            return 1;
        }
        written = arguments(v.subspan(i + 1, end - i - 1), ctx, primary);
        if (diag.stopped())
            return 1;
        i = end + 1;
    }
    bool function = primary.kind == "fn" || primary.kind == "fn1" || primary.kind == "method";
    bool call = function && at(v, i, "(");
    if (!call && function && !angles && primary.generic) {
        if (ctx.capturing)
            return 0;
        diag.report(D::err_function_request, token.site, {primary.name.text});
        return 1;
    }
    if (!call && !primary.generic && ctx.destination.empty() && ctx.capturing)
        return 0;
    std::vector<Operand> actual;
    if (call) {
        auto end = matching(v, i);
        if (end == v.size()) {
            expected(token.site, "')'");
            return 1;
        }
        actual = operands(v.subspan(i + 1, end - i - 1), ctx, builder ? &primary : nullptr,
                          nested != nullptr);
        if (diag.stopped())
            return 1;
        i = end + 1;
    }
    if (!primary.generic) {
        auto chosen = overloaded ? overload(g, actual, ctx, call, token.site, member != nullptr)
                                 : &g.definitions.back();
        if (!chosen)
            return i;
        auto prefix = ctx.module == ref.module ? "" : qualifier(m.name) + "::";
        state.symbols[chosen->id].uses.push_back(token.site);
        if (primary.kind == "method") {
            auto name =
                member ? chosen->concrete : prefix + chosen->owner + "::" + chosen->concrete;
            out.push_back(token.spell(name));
        } else if (compiler_call) {
            Context body{ref.module};
            body.compiler_body = true;
            body.plain_function = true;
            body.origin =
                sources.origins.add({token.site, token.origin, "evaluation of " + token.text});
            auto pos = out.size();
            instantiate(*chosen, body, {}, actual, call, out, token);
            if (pos < out.size())
                out[pos].text = prefix + out[pos].text;
        } else
            out.push_back(token.spell(prefix + chosen->concrete));
    } else {
        Context body{ref.module};
        body.owner = primary.owner;
        body.request = ctx.definition.unit ? ctx.definition : workspace->position(ctx.module);
        body.enclosing_request = ctx.origin;
        body.request_depth = ctx.request_depth + 1;
        if (body.request_depth > request.limits.specialization_depth) {
            diag.report(
                D::err_eval_limit, token.site,
                {"specialization depth", std::to_string(request.limits.specialization_depth)});
            return i;
        }
        body.origin =
            sources.origins.add({token.site, token.origin, "request for " + primary.name.text});
        body.names = LocalScope(primary.enclosing);
        // The checked signature is enough to capture a call.
        bool waits = ctx.operand && !ctx.evaluating && !ctx.type_query && primary.kind == "fn";
        body.compiler_body = ctx.compiler_body || ctx.evaluating || ctx.type_query || waits;
        body.destination = ctx.destination;
        if (!deduce(primary, written, actual, call, body, token.site) || diag.stopped())
            return i;
        auto selected = specialize(g, written, body, token.site);
        if (!selected)
            return i;
        if (member)
            body.names.permission("self", member->writable);
        body.definition = selected->position;
        if (selected->author != selected->module) {
            body.author = selected->author;
            body.allow_modules = false;
        }
        if (selected->forward && body.compiler_body && selected->kind != "struct" &&
            !ctx.type_query && !waits) {
            diag.report(D::err_generic_definition, token.site,
                        {primary.name.text, primary.name.text + list_text(written)});
            return i;
        }
        for (auto &b : written)
            workspace->carry(b, ref.module, token.site);
        for (auto &[key, b] : body.names.bindings())
            if (b->binder)
                workspace->carry(*b, ref.module, token.site);
        if (diag.stopped())
            return i;
        state.symbols[selected->id].uses.push_back(token.site);
        auto &info = state.specializations[body.origin];
        info.family = primary.id;
        info.selected = selected->id;
        info.name =
            state.present(m.name + "::" + (primary.owner.empty() ? "" : primary.owner + "::") +
                          primary.name.text);
        for (size_t j = 0; j < written.size(); ++j) {
            auto last = std::min(j, primary.binders.size() - 1);
            auto &binder = primary.binders[last];
            auto name = binder.name.text;
            if (compact(binder.type) == "meta::Args")
                name += "[" + std::to_string(j - last) + "]";
            auto argument = inspect(written[j], name);
            argument.declaration = binder.name.site;
            info.arguments.push_back(std::move(argument));
        }
        auto pos = out.size();
        if (builder) {
            workspace->request_view(body, "builder " + std::to_string(body.origin.index), written,
                                    token.site);
            if (nested)
                *nested = {selected, std::move(body), std::move(actual), token};
            else
                build_fragment(*selected, body, actual, *fragment, token);
            return i;
        }
        instantiate(*selected, body, written, actual, call, out, token);
        if (diag.stopped() || out.size() == pos)
            return i;
        if (waits)
            out[pos].callee = workspace->program.registry.at(m.name + "::" + out[pos].text);
        if (!member && !primary.owner.empty())
            out[pos].text = primary.owner + "::" + out[pos].text;
        if (!member && ctx.module != ref.module)
            out[pos].text = qualifier(m.name) + "::" + out[pos].text;
    }
    if (call) {
        out.push_back(generated(token, "("));
        for (size_t j = 0; j < actual.size(); ++j) {
            if (j)
                out.push_back(generated(token, ","));
            append(out, actual[j].words);
        }
        out.push_back(generated(token, ")"));
    }
    return i;
}

// A body inside another request or insertion already has the path from
// there. It decides which C types are complete, so it stays the parent.
// This request comes first in a message, and its own path last. A compiler
// body can serve many calls, and the request is only the first of them.
void Session::locate(Tokens &tokens, OriginId request, bool compiler) {
    std::map<OriginId, OriginId> paths;
    for (auto &t : tokens) {
        auto &path = paths[t.origin];
        if (!path) {
            auto own = sources.origins[request];
            own.alternatives.push_back(std::exchange(own.parent, t.origin));
            path = t.origin ? sources.origins.add(std::move(own)) : request;
            if (compiler)
                first_requests.insert(path);
        }
        t.origin = path;
    }
}

void Session::instantiate(const Definition &def, Context &ctx, const std::vector<Binding> &args,
                          std::vector<Operand> &actual, bool call, Tokens &out, const Token &site) {
    auto &m = inputs.modules[def.module];
    bool function = def.kind == "fn" || def.kind == "method";
    ctx.visibility = def.order;
    ctx.additions = std::make_shared<std::set<size_t>>();
    std::string key = m.name + "::" + (def.owner.empty() ? "" : def.owner + "::") +
                      (def.concrete.empty() ? def.name.text : def.concrete) + list_text(args);
    for (auto &arg : args)
        for (auto &[offset, ptr] : arg.read().pointers) {
            if (ptr->kind != interp::Pointer::Kind::Function || !ptr->function)
                continue;
            auto c = workspace->program.symbols[ptr->function].foreign;
            if (c)
                key += "/" + workspace->foreign_identity(c);
        }
    if (def.local_output)
        key += "@" + std::to_string(def.order);
    bool compiler = ctx.compiler_body && function;
    auto dest = destination_types(ctx.destination);
    struct Expanded {
        const Parameter *param;
        std::string name;
        const Binding *element = nullptr;
        bool choose = false, writable = false;
    };
    std::vector<Expanded> slots;
    Tokens receiver;
    for (auto &param : def.parameters) {
        if (param.name == "self") {
            if (at(param.prefix, 2, "?") && at(param.prefix, 0, "&") &&
                at(param.prefix, 1, "mut")) {
                auto writable = ctx.names.permission("self").value_or(false);
                append(receiver, View(param.prefix).first(writable ? 2 : 1));
                key += writable ? "+w" : "+r";
            } else {
                append(receiver, param.prefix);
                ctx.names.permission("self",
                                     at(param.prefix, 1, "mut") || at(param.prefix, 0, "mut"));
            }
            receiver.push_back(param.name);
            continue;
        }
        auto &pat = param.type;
        bool choose = at(pat, 0, "mut") && at(pat, 1, "?");
        size_t head = at(pat, 0, "mut") ? (choose ? 2 : 1) : 0;
        if (at(pat, 1, "<") && head)
            head = matching(pat, 1) + 1;
        auto b = head < pat.size() ? ctx.names.binding(pat[head].text) : Bound{};
        if (b && b->form == Form::List &&
            std::all_of(pat.begin() + head + 1, pat.end(), [](auto &p) { return p == "*"; })) {
            auto list = std::make_shared<Binding>();
            list->name = param.name.text;
            list->form = Form::List;
            list->site = param.name.site;
            for (auto &el : b->entries) {
                auto entry = param.name.text + "_" + std::to_string(list->entries.size());
                if (el.form != Form::Type) {
                    diag.report(D::err_binder_kind, site.site, {pat[head].text, "a type", el.type});
                    return;
                }
                slots.push_back({&param, entry, &el, choose});
                Binding value{Form::Parameter};
                value.name = entry;
                value.site = param.name.site;
                value.tokens.push_back(param.name.spell(entry));
                list->entries.push_back(std::move(value));
            }
            ctx.names.bind(param.name.text, list);
        } else
            slots.push_back({&param, param.name.text, nullptr, choose});
    }
    if (call && slots.size() != actual.size()) {
        diag.report(D::err_phase_arguments, site.site,
                    {def.name.text, "the selected header has a different arity"});
        return;
    }
    for (size_t i = 0; i < slots.size(); ++i) {
        auto &s = slots[i];
        auto &pat = s.param->type;
        if (s.choose) {
            if (!call && dest.size() != slots.size()) {
                diag.report(D::err_function_selection, site.site, {def.name.text})
                    .explain("the permission of " + s.name + " needs a destination");
                return;
            }
            auto &t = call ? actual[i].type : dest[i];
            s.writable = t.starts_with("mut ");
            key += s.writable ? "+w" : "+r";
            ctx.names.permission(s.name, s.writable);
        } else if (!pat.empty() && pat.back() == "*" && !at(pat, 1, "<"))
            ctx.names.permission(s.name, at(pat, 0, "mut"));
    }
    Instance inst;
    inst.family = m.name + "::" + def.name.text;
    inst.arguments = args;
    if (compiler)
        key += compiler_key;
    inst.name = instance_name(def, key);
    ctx.definition = def.position;
    workspace->request_view(ctx, inst.name, args, site.site);
    if (diag.stopped())
        return;
    for (size_t i = 0; i < slots.size(); ++i) {
        auto &s = slots[i];
        auto &p = *s.param;
        View pat = p.type;
        std::string t;
        if (s.element) {
            t = s.element->type;
            while (!pat.empty() && pat.back() == "*") {
                t = pointer(t, false);
                pat = pat.first(pat.size() - 1);
            }
            if (s.choose ? s.writable : at(pat, 0, "mut"))
                t = "mut " + t;
            auto list = ctx.names.binding(p.name.text);
            auto index = i - (slots.size() - list->entries.size());
            list->entries.at(index).type = t;
        } else if (s.choose)
            t = std::string(s.writable ? "mut " : "") + type(pat.subspan(2), ctx);
        else
            t = type(pat, ctx);
        if (diag.stopped())
            return;
        if (call && at(p.type, 0, "mut") && at(p.type, 1, "<") && t.starts_with("mut ") &&
            actual[i].identity && workspace->program.types[actual[i].identity].pointer() &&
            !workspace->program.types[actual[i].identity].writable) {
            diag.report(D::err_permission_mismatch, span(actual[i].words),
                        {spelling(actual[i].words), p.name.text})
                .note(D::note_declaration, p.name.site, {p.name.text});
            return;
        }
        inst.parameters.push_back(t);
        ctx.names.parameter(s.name, t, p.name.site, !p.prefix.empty() && p.prefix.back() == "mut");
        if (call && actual[i].type.empty() && t.starts_with("fn(") && !actual[i].words.empty()) {
            auto receiver = ctx;
            receiver.destination = t;
            Tokens resolved;
            rewrite(actual[i].words, receiver, resolved);
            actual[i].words = std::move(resolved);
        }
    }
    if (function)
        inst.result = type(def.result, ctx);
    if (auto it = state.specializations.find(ctx.origin); it != state.specializations.end())
        it->second.permissions = ctx.names.permissions();
    if (diag.stopped())
        return;
    out.push_back(site.spell(inst.name));
    if (instance_keys.contains(key)) {
        if (def.kind == "let" && !selecting.empty() && selecting.back() != inst.name &&
            std::find(selecting.begin(), selecting.end(), inst.name) != selecting.end())
            diag.report(D::err_variable_cycle, site.site,
                        {display_names.at(inst.name), display_names.at(selecting.back())});
        return;
    }
    if (!concrete_names.insert(inst.name).second) {
        diag.report(D::err_generated_duplicate, site.site, {inst.name});
        return;
    }
    auto shown = def.generic ? describe_arguments(m.id, args) : "";
    display_names[inst.name] = m.name + "::" + def.name.text + shown;
    instances[inst.name] = inst;
    auto &saved = *instance_keys.emplace(key, inst.name).first;
    if (def.kind == "struct") {
        select_record(def, inst, ctx);
        return;
    }
    if (def.kind == "let") {
        selecting.push_back(inst.name);
        in_definition(def.author, [&] { variable(def, ctx, inst, site); });
        selecting.pop_back();
        return;
    }
    auto concrete = function_header(def, inst, ctx, receiver);
    if (diag.stopped())
        return;
    auto body = ctx;
    body.concrete = true;
    if (compiler && def.kind == "fn") {
        // A compiler call needs a checked signature now, but the body is
        // prepared only when control actually reaches it in the interpreter.
        Pending task{&def, concrete, body, site, &saved.first};
        concrete.push_back(generated(concrete.back(), ";"));
        auto id = workspace->compiler(def.module, forward_signature(concrete), true);
        if (id)
            deferred.emplace(id, std::move(task));
        return;
    }
    if (!compiler && def.kind != "method") {
        queue.push_back(Pending{&def, concrete, body, site});
        concrete.push_back(generated(concrete.back(), ";"));
        emit(forward_signature(concrete), def.module);
        return;
    }
    if (def.forward) {
        diag.report(D::err_eval_body, site.site, {def.name.text});
        return;
    }
    append(concrete, def.body);
    locate(concrete, ctx.origin, compiler);
    in_definition(def.author, [&] {
        Tokens prepared;
        body.defer_methods = true;
        body.scope = Context::Scope::Impl;
        item(concrete, body, prepared);
        if (diag.stopped())
            return;
        Tokens block = {generated(def.name, "impl"), owner_token(def.module, def.owner, def.name),
                        generated(def.name, "{")};
        append(block, prepared);
        block.push_back(generated(def.name, "}"));
        emit(block, def.module, compiler);
    });
}
void Session::variable(const Definition &def, Context &ctx, const Instance &inst,
                       const Token &site) {
    auto &m = inputs.modules[def.module];
    if (def.body.size() < 2) {
        expected(def.name.site, "a variable selection body");
        return;
    }
    ctx.scope = def.local_output ? Context::Scope::Block : Context::Scope::Module;
    ctx.selecting_variable = true;
    ctx.concrete = true;
    Tokens decl;
    prepare(View(def.body).subspan(1, def.body.size() - 2), ctx, decl);
    if (diag.stopped())
        return;
    size_t head = at(decl, 1, "[") ? matching(decl, 1) + 1 : 1;
    if (at(decl, head, "mut"))
        ++head;
    if (decl.size() < head + 4 || decl.back() != ";" || !at(decl, 0, "let") ||
        !at(decl, head, def.name.text) || next_item(decl) != decl.size() ||
        !at(decl, head + 1, ":")) {
        diag.report(D::err_generic_let_result, site.site, {def.name.text});
        return;
    }
    auto eq = std::find(decl.begin() + head + 2, decl.end(), "=");
    if (eq == decl.end())
        eq = decl.end() - 1;
    auto &selected = instances.at(inst.name);
    selected.result = canonical(compact(View(decl.begin() + head + 2, eq)));
    selected.variable = true;
    decl[head].text = inst.name;
    if (def.published)
        decl.insert(decl.begin(), generated(def.name, "pub", Kind::Keyword));
    decl.front().comment = "let " + def.name.text + describe_arguments(m.id, inst.arguments);
    if (def.local_output)
        append(*def.local_output, decl);
    else
        emit(decl, m.id);
}

const mir::Body *Session::prepare_call(front::SymbolId id, Span call) {
    auto f = deferred.find(id);
    if (diag.stopped())
        return nullptr;
    auto method = method_of.find(id);
    if (f == deferred.end() && method == method_of.end())
        return workspace->function(id);
    // Observers see the same preparations and the same checks as a normal
    // run. Count the nested calls and instructions even when reusing work.
    // Near a limit, prepare again for the diagnostic at the offending site.
    if (auto cached = pure.find(id); cached != pure.end()) {
        auto &saved = cached->second;
        auto peak = execution.depth + saved.nested_calls;
        if (peak <= interp::Execution::max_depth &&
            saved.steps <= request.limits.instructions - execution.steps) {
            execution.deepest = std::max(execution.deepest, peak);
            execution.steps += saved.steps;
            return saved.body;
        }
    }
    if (compiler_depth >= 128) {
        diag.report(D::err_eval_limit, workspace->location(call).source,
                    {"nested preparation", "128"});
        return nullptr;
    }
    ++compiler_depth;
    auto prior = std::exchange(execution.deepest, execution.depth);
    auto unwind = llvm::scope_exit([&] {
        execution.deepest = std::max(prior, execution.deepest);
        --compiler_depth;
    });
    auto start = execution.steps;
    // A first specialization or library request does work only once. Do
    // not count it against later calls. An allocation needs a fresh check.
    auto dependencies = [&] {
        return std::tuple{variable_uses, instances.size(), supplied.size(), next_allocation};
    };
    auto before = dependencies();
    auto finish = [&](front::SymbolId fn, Context &ctx, View recipe) -> const mir::Body * {
        if (!fn || diag.stopped())
            return nullptr;
        if (request.observe) {
            arguments_of[fn] = visible_values(ctx);
            for (auto &b : *ctx.on_return)
                arguments_of[fn].push_back(b);
        }
        bool once = !ctx.on_return->empty();
        if (once)
            cleanups[fn] = {ctx.module, std::move(*ctx.on_return)};
        auto body = workspace->function(fn);
        // New compile-time variables belong to one call. Inserted code is the
        // same for every call, unless a builder has used such a variable.
        bool own = once || std::any_of(recipe.begin(), recipe.end(),
                                       [](auto &t) { return t == "$" || t == "let1"; });
        // A compiler object belongs to the active module view. A body
        // that names one must bind it again on the next invocation.
        if (body && !own && dependencies() == before &&
            std::none_of(body->bindings.begin(), body->bindings.end(),
                         [&](auto &entry) { return compiler_storage.contains(entry.first); }))
            pure[id] = {body, execution.steps - start, execution.deepest - execution.depth};
        return body;
    };
    if (method != method_of.end()) {
        auto &recipe = methods.at(method->second - 1);
        auto ctx = recipe.context;
        ctx.compiler_body = true;
        ctx.on_return = std::make_shared<std::vector<Bound>>();
        ctx.origin =
            sources.origins.add({workspace->location(call).source, ctx.origin, "compiler call"});
        first_requests.insert(ctx.origin);
        auto &site = recipe.source[recipe.head];
        Tokens words;
        if (!ctx.owner.empty())
            words = {generated(site, "impl", Kind::Keyword),
                     owner_token(ctx.module, ctx.owner, site), generated(site, "{")};
        procedure(recipe.source, ctx, words, recipe.head);
        if (diag.stopped())
            return nullptr;
        if (!ctx.owner.empty())
            words.push_back(generated(site, "}"));
        auto fn = workspace->compiler(ctx.module, words, false, id);
        return finish(fn, ctx, recipe.source);
    }
    auto &task = f->second;
    auto &decl = *task.source;
    Context ctx = task.context;
    first_requests.insert(ctx.origin);
    ctx.on_return = std::make_shared<std::vector<Bound>>();
    auto tokens = task.header;
    auto &signature = workspace->program.symbols[id];
    auto index = std::find(tokens.begin(), tokens.end(), signature.name) - tokens.begin();
    if (size_t(index) >= tokens.size())
        throw CompilerError("staging", "missing activation name", call);
    auto name = "__huc_body_" + std::to_string(++activation);
    display_names[name] = display_names.at(signature.name);
    tokens[index].text = name;
    append(tokens, decl.body);
    if (decl.body.empty()) {
        diag.report(D::err_eval_body, task.request.site, {decl.name.text});
        return nullptr;
    }
    for (auto &t : tokens)
        if (!t.origin)
            t.origin = ctx.origin;
    Tokens prepared;
    item(tokens, ctx, prepared);
    if (diag.stopped())
        return nullptr;
    auto concrete = workspace->compiler(decl.module, prepared, false);
    return finish(concrete, ctx, decl.body);
}

void Session::drain() {
    while (!queue.empty() && !diag.stopped()) {
        auto next = std::move(queue.front());
        queue.pop_front();
        if (auto saved = std::get_if<uint32_t>(&next)) {
            auto &method = methods.at(*saved - 1);
            in_definition(method.context.source(), [&] { prepare_method(*saved); });
            continue;
        }
        auto &task = std::get<Pending>(next);
        auto &def = *task.source;
        if (def.forward) {
            diag.report(D::err_generic_definition, task.request.site,
                        {def.name.text, def.name.text});
            return;
        }
        Tokens tokens = std::move(task.header);
        append(tokens, def.body);
        locate(tokens, task.context.origin, false);
        task.context.visibility = def.order;
        in_definition(def.author, [&] {
            Tokens body;
            item(tokens, task.context, body);
            if (!diag.stopped()) {
                emit(body, def.module);
                workspace->sync();
                if (!publishing)
                    publish_after();
            }
        });
    }
}
} // namespace huc::stage

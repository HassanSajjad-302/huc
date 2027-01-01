#include "huc/common/Numbers.h"
#include "huc1/Workspace.h"
#include <algorithm>

namespace huc::stage {
Binding Session::select(const Binding &list, View index, Context &ctx) {
    auto reject = [&](std::string reason) {
        diag.report(D::err_list_index, index.empty() ? list.site : span(index),
                    {list.name, std::move(reason)});
        return Binding{};
    };
    if (index.empty())
        return reject("an index is required");
    uint64_t i;
    if (index.size() == 1 && index.front().kind == Kind::Integer) {
        auto n = syntax::parse_number(index.front().text);
        if (!n.valid)
            return reject("invalid integer");
        auto value = Integer(n.digits, n.base);
        if (!value.fits(64, false))
            return reject("the index is too large");
        i = value.low_bits();
    } else {
        auto n = evaluate(index, ctx);
        if (diag.stopped())
            return {};
        if (!(n.type.starts_with('i') || n.type.starts_with('u')))
            return reject("expected an integer");
        if (n.type.starts_with('i') && !n.read().bytes.empty() && (n.read().bytes.back() & 128))
            return reject("the index is negative");
        i = n.read().bits();
    }
    if (i >= list.entries.size())
        return reject("index " + std::to_string(i) + " for " + std::to_string(list.entries.size()) +
                      " entries");
    return list.entries[i];
}

// A function value has one semantic target but the printed program
// and an evaluation need different bodies. Naming a specialization in
// the compiler alone must not enqueue its program body.
std::string Session::materialize(const Binding &b, Context &ctx, const Token &site) {
    auto pointer = b.read().address();
    auto &p = workspace->program;
    if (b.identity && p.types[b.identity].slot()) {
        auto &fn = p.types[b.identity].signature;
        auto encoded = b.read().bits();
        if (!encoded)
            return "as<" + b.type + ">(null)";
        auto owner = p.types[fn.parameters.front()].element;
        auto &slots = p.types[owner].slots;
        auto index = (encoded - 1) / 8;
        if (index >= slots.size() || !slots[index])
            return {};
        auto name = type_name(p, owner) + "::" + p.symbols[slots[index]].name;
        return "as<" + b.type + ">(" + name + ")";
    }
    if (pointer.kind != interp::Pointer::Kind::Function || ctx.compiler_body || ctx.evaluating)
        return literal(b);
    if (pointer.function && p.symbols[pointer.function].foreign) {
        workspace->check_c_target(p.symbols[pointer.function].foreign, ctx.module, site.site);
        if (diag.stopped())
            return {};
    }
    auto callback = [&](std::string name) {
        if (pointer.object_type && b.identity && pointer.object_type != b.identity)
            return "ptr_as<" + b.type + ">(" + name + ")";
        if (pointer.function && p.symbols[pointer.function].slot >= 0)
            return "as<" + b.type + ">(" + name + ")";
        return name;
    };
    auto ref = p.registry.find(pointer.text);
    if (ref == p.registry.end())
        return callback(literal(b));
    auto pending = deferred.find(ref->second);
    if (pending == deferred.end())
        return callback(literal(b));
    auto &task = pending->second;
    auto &def = *task.source;
    auto &selected = instances.at(p.symbols[ref->second].name);
    Context printed = task.context;
    printed.compiler_body = false;
    printed.destination = selected.signature();
    printed.origin =
        sources.origins.add({site.site, site.origin, "function value of " + def.name.text});
    std::vector<Operand> no_args;
    Tokens name;
    instantiate(def, printed, selected.arguments, no_args, false, name, site);
    if (diag.stopped() || name.empty())
        return {};
    return callback(qualifier(inputs.modules[def.module].name) + "::" + name.front().text);
}

size_t Session::expand_binding(View v, Context &ctx, Tokens &out, Bound value, size_t count) {
    using Form = Binding::Form;
    auto t = v.front();
    if (!t.origin)
        t.origin = ctx.origin;
    if (value->id)
        state.symbols[value->id].uses.push_back(v[count - 1].site);
    auto site = t.site.through(v[count - 1].site);
    if (value->id && ctx.forbidden_captures.contains(value->id)) {
        diag.report(D::err_compiler_capture, site, {value->name})
            .note(D::note_declaration, value->site, {value->name});
        return count;
    }
    if (value->form == Form::List) {
        if (at(v, count, ".") && at(v, count + 1, "size") && at(v, count + 2, "(") &&
            at(v, count + 3, ")")) {
            if (!value->binder) {
                diag.report(D::err_list_use, site, {value->name, "an object with a size member"});
                return count;
            }
            out.push_back(
                generated(t, std::to_string(value->entries.size()) + "u64", Kind::Integer));
            return count + 4;
        }
        if (at(v, count, "[")) {
            auto end = matching(v, count);
            if (end == v.size()) {
                expected(site, "']'");
                return count;
            }
            auto elem = select(*value, v.subspan(count + 1, end - count - 1), ctx);
            count = end + 1;
            value = std::make_shared<Binding>(std::move(elem));
            if (diag.stopped())
                return count;
        } else {
            size_t suffix = count;
            if (value->binder)
                while (at(v, suffix, "*"))
                    ++suffix;
            if (!out.empty() && out.back() != "(" && out.back() != "," && out.back() != "<" &&
                out.back() != "mut") {
                diag.report(D::err_list_use, site, {value->name, "one value"});
                return count;
            }
            if (value->entries.empty()) {
                if (at(v, suffix, ","))
                    ++suffix;
                else if (!out.empty() && out.back() == ",")
                    out.pop_back();
            }
            for (size_t i = 0; i < value->entries.size(); ++i) {
                auto &b = value->entries[i];
                if (i)
                    out.push_back(generated(t, ","));
                if (value->binder) {
                    if (suffix > count && b.form != Form::Type) {
                        diag.report(D::err_list_use, site,
                                    {value->name, "a list of pointer types"});
                        return count;
                    }
                    auto text = b.form == Form::Type ? b.type : materialize(b, ctx, t);
                    if (text.empty()) {
                        diag.report(D::err_materialize, site, {b.type});
                        return count;
                    }
                    if (suffix > count && (text.starts_with("mut ") || text.starts_with("fn(")))
                        text = "(" + text + ")";
                    out.push_back(t.spell(text));
                    append(out, v.subspan(count, suffix - count));
                } else
                    append(out, b.tokens);
            }
            return suffix;
        }
    }
    if (value->form == Form::Family) {
        if (at(v, count, "<")) {
            if (auto used = resolve(v, ctx, out))
                return used;
        }
        diag.report(D::err_binder_kind, site,
                    {value->name, "a family application", "a family name"});
        return count;
    }
    if (value->form == Form::Parameter) {
        append(out, value->tokens);
        return count;
    }
    if (value->form == Form::Capture) {
        diag.report(D::err_expr_value, site, {value->name});
        return count;
    }
    if (value->form == Form::Code || value->form == Form::Block || value->form == Form::Name) {
        diag.report(D::err_phase_escape, site, {value->name});
        return count;
    }
    if (!ctx.compiler_body && !ctx.evaluating && value->identity &&
        workspace->program.types[value->identity].callable() && !value->read().truth() &&
        at(v, count, "(")) {
        diag.report(D::err_retained_null_call, site);
        return count;
    }
    auto token = t;
    token.site = t.site.through(v[count - 1].site);
    if (ctx.compiler_body && value->writable && ctx.plain_function && !value->binder &&
        !ctx.names.binding(value->name)) {
        diag.report(D::err_compiler_mutable, site, {value->name})
            .note(D::note_declaration, value->site, {value->name});
        return count;
    }
    if (ctx.compiler_body && !ctx.ports && value->form == Form::Value && value->temporary &&
        !value->binder) {
        // A compile-time loop fixes each input before the next iteration.
        // Materialize the value without keeping its retired storage alive.
        if (value->identity && workspace->program.types[value->identity].advanced) {
            diag.report(D::err_compiler_capture, site, {value->name});
            return count;
        }
        value = std::make_shared<Binding>(*value);
        value->freeze();
        value->object = ++next_object;
        value->temporary = false;
        value->writable = false;
        if (ctx.on_return)
            ctx.on_return->push_back(value);
    }
    bool input = ctx.capture_values && !value->temporary && !value->binder;
    if ((ctx.ports || ctx.compiler_body || input) && value->form == Form::Value &&
        (!value->binder || literal(*value).empty() ||
         (value->identity && workspace->program.types[value->identity].callable()))) {
        if (!value->object)
            value->object = ++next_object;
        auto key = "__huc_binding_" + std::to_string(value->object);
        display_names[key] = value->name;
        if (ctx.ports)
            ctx.ports->emplace(key, value);
        else {
            auto id = workspace->port(ctx.module, key, *value);
            if (id)
                compiler_storage[id] = value;
        }
        token.text = key;
        if (input)
            token.input = value->identity;
    } else if (value->form == Form::Type) {
        token.text = value->type;
        if (at(v, count, "(") && at(v, count + 1, ")")) {
            auto &types = workspace->program.types;
            auto id = types.named(value->type);
            if (id && types[id].object()) {
                auto zero = value->type == "bool"                  ? "false"
                            : value->type == "c8"                  ? "'\\0'"
                            : types[id].kind == front::Kind::Float ? "0.0" + value->type
                                                                   : "0" + value->type;
                out.push_back(token.spell(zero));
                return count + 2;
            }
            if (value->type.ends_with("*")) {
                out.push_back(token.spell("as<" + value->type + ">(null)"));
                return count + 2;
            }
        }
        if (at(v, count, "*") &&
            (value->type.starts_with("mut ") || value->type.starts_with("fn(")))
            token.text = "(" + token.text + ")";
    } else {
        token.text = materialize(*value, ctx, token);
        token.materialized = true;
        if (token.text.empty()) {
            diag.report(D::err_materialize, site, {value->type});
            return count;
        }
    }
    if (value->site)
        token.origin = sources.origins.add({value->site, t.origin, "binding of " + value->name});
    out.push_back(std::move(token));
    return count;
}

size_t Session::permission(View v, Context &ctx, Tokens &out) {
    bool query = at(v, 0, "meta");
    size_t open = query ? 3 : 1;
    if (!at(v, open, query ? "(" : "<"))
        return 0;
    auto end = matching(v, open);
    auto site = v.front().site;
    if (end == v.size()) {
        expected(site, query ? "')'" : "'>'");
        return 1;
    }
    auto operand = v.subspan(open + 1, end - open - 1);
    std::string source = compact(operand);
    auto permission = ctx.names.permission(source);
    bool reference = operand.size() == 1 && permission.has_value();
    if (operand.size() >= 3 && at(operand, 1, "[")) {
        auto binding = ctx.names.binding(operand[0].text);
        if (binding && binding->form == Binding::Form::List && !binding->binder &&
            matching(operand, 1) + 1 == operand.size()) {
            auto entry = select(*binding, operand.subspan(2, operand.size() - 3), ctx);
            if (diag.stopped())
                return end + 1;
            source = entry.name;
            permission = ctx.names.permission(source);
            reference = true;
        }
    }
    bool writable = false;
    auto local = ctx.names.runtime(source);
    if (reference || query || local) {
        // A parameter spelled with a type alias need not end in '*'.
        if (!permission && local && local->parameter) {
            auto id = local_type(ctx, source, span(operand));
            if (id && workspace->program.types[id].pointer())
                permission = workspace->program.types[id].writable;
        }
        if (!permission) {
            diag.report(D::err_permission_source, span(operand), {source});
            return end + 1;
        }
        writable = *permission;
    } else if (source == "true" || source == "false")
        writable = source == "true";
    else {
        auto flag = evaluate(operand, ctx);
        if (diag.stopped())
            return end + 1;
        if (flag.type != "bool") {
            diag.report(D::err_permission_bool, span(operand), {flag.type});
            return end + 1;
        }
        writable = flag.read().truth();
    }
    if (query)
        out.push_back(generated(v.front(), writable ? "true" : "false", Kind::Keyword));
    else if (writable)
        out.push_back(v.front());
    return end + 1;
}
} // namespace huc::stage

#include "huc1/Workspace.h"
#include <algorithm>
#include <cctype>

namespace huc::stage {
namespace {
using Form = Binding::Form;

Tokens material(Session &session, const Binding &b, const Token &where) {
    Tokens out;
    switch (b.form) {
    case Form::Code:
    case Form::Name:
    case Form::Parameter:
        append(out, b.tokens);
        break;
    case Form::Block:
        out.push_back(generated(where, "$body", Kind::Phase));
        break;
    case Form::Capture:
        out.push_back(generated(where, "("));
        append(out, b.tokens);
        out.push_back(generated(where, ")"));
        // The parentheses belong to the argument.
        if (!b.tokens.empty())
            out.front().origin = out.back().origin = b.tokens.front().origin;
        break;
    case Form::Family:
        session.diag.report(D::err_materialize, where.site, {b.type});
        return {};
    case Form::Type:
        out.push_back(generated(where, b.type, Kind::Builtin));
        if (b.identity)
            out.back().substitution = session.substitutions.add(b);
        break;
    case Form::Value: {
        auto value = literal(b);
        bool function = b.identity && session.workspace->program.types[b.identity].callable();
        if (function && value.empty()) {
            Context source;
            source.compiler_body = true;
            value = session.materialize(b, source, where);
        }
        if (value.empty()) {
            session.diag.report(D::err_materialize, where.site, {b.type});
            return {};
        }
        auto kind = b.bytes || value.starts_with('"')    ? Kind::String
                    : value.starts_with('\'')            ? Kind::Character
                    : b.type == "bool"                   ? Kind::Keyword
                    : b.type == "f32" || b.type == "f64" ? Kind::Float
                                                         : Kind::Integer;
        out.push_back(generated(where, std::move(value), kind));
        out.back().materialized = true;
        if (function)
            out.back().substitution = session.substitutions.add(b);
        break;
    }
    case Form::List:
        break;
    }
    return out;
}
} // namespace

// Substitutions are resolved while the fragment is constructed. Token
// lists stay grouped until the receiving invocation supplies the commas.
Binding Session::substitute(View v, Context &ctx) {
    Binding code{Form::Code};
    code.type = "meta::Code";
    code.site = span(v);
    auto &out = code.tokens;
    bool join = false;
    for (size_t i = 0; i < v.size() && !diag.stopped();) {
        auto t = v[i++];
        if (!t.origin)
            t.origin = ctx.origin;
        if (t != "$") {
            join = t.kind == Kind::Name;
            out.push_back(std::move(t));
            continue;
        }
        if (i == v.size()) {
            expected(t.site, "a substitution binding");
            return {};
        }
        auto &n = v[i];
        size_t used;
        auto b = find(ctx, v.subspan(i, 1), used);
        if (!b) {
            auto id = ctx.names.runtime(n.text) ? D::err_preparation_value : D::err_unknown_name;
            diag.report(id, n.site, {n.text});
            return {};
        }
        ++i;
        if (b->id)
            state.symbols[b->id].uses.push_back(n.site);
        if (b->form == Form::List && at(v, i, "[")) {
            auto end = matching(v, i);
            if (end == v.size()) {
                expected(n.site, "']'");
                return {};
            }
            b = std::make_shared<Binding>(select(*b, v.subspan(i + 1, end - i - 1), ctx));
            i = end + 1;
            if (diag.stopped())
                return {};
        }
        if (b->form == Form::Value && !b->bytes &&
            (b->type == "std::String" || b->type == "std::StringView")) {
            auto view = b->read();
            if (b->type == "std::String") {
                Context local{ctx.module};
                local.names.bind("__huc_text", b);
                Tokens expr{generated(n, "__huc_text", Kind::Name), generated(n, "."),
                            generated(n, "view", Kind::Name), generated(n, "("), generated(n, ")")};
                view = evaluate(expr, local).read();
            }
            if (diag.stopped())
                return {};
            b = std::make_shared<Binding>(*b);
            b->bytes = view_bytes(view, n.site, diag);
            if (!b->bytes)
                return {};
        }
        if (join && t.adjacent && !out.empty()) {
            std::string suffix;
            if (b->form == Form::Name && !b->tokens.empty())
                suffix = b->tokens.front().text;
            else if (b->form == Form::Value) {
                auto digits = value_text(*b);
                if (!digits.empty() && std::all_of(digits.begin(), digits.end(),
                                                   [](char c) { return c >= '0' && c <= '9'; }))
                    suffix = digits;
            }
            if (suffix.empty()) {
                diag.report(D::err_builder_name, n.site,
                            {"the suffix needs a name or a nonnegative integer"});
                return {};
            }
            out.back().text += suffix;
            out.back().site = out.back().site.through(n.site);
            continue;
        }
        join = b->form == Form::Name;
        t.site = t.site.through(n.site);
        if (b->form == Form::List) {
            auto items = std::make_shared<Tokens>();
            size_t suffix = i;
            if (b->binder)
                while (at(v, i, "*"))
                    ++i;
            for (auto &entry : b->entries) {
                if (!items->empty())
                    items->push_back(generated(t, ","));
                auto part = material(*this, entry, t);
                if (i > suffix) {
                    if (entry.form != Form::Type) {
                        diag.report(D::err_list_use, n.site, {n.text, "a list of pointer types"});
                        return {};
                    }
                    if (entry.type.starts_with("mut ") || entry.type.starts_with("fn(")) {
                        items->push_back(generated(t, "("));
                        append(*items, part);
                        items->push_back(generated(t, ")"));
                    } else
                        append(*items, part);
                    append(*items, v.subspan(suffix, i - suffix));
                } else
                    append(*items, part);
            }
            t.text = "$" + n.text + std::string(i - suffix, '*');
            t.expansion = std::move(items);
            out.push_back(std::move(t));
        } else {
            auto part = material(*this, *b, t);
            if (!part.empty())
                part[0].adjacent = false;
            for (auto &token : part) {
                Origin from{t.site, token.origin ? token.origin : ctx.origin,
                            "substitution of " + n.text};
                if (b->form == Form::Capture && !token.origin)
                    from.written = ctx.enclosing_request;
                token.origin = sources.origins.add(std::move(from));
                out.push_back(std::move(token));
            }
            code.needs_block |= b->form == Form::Block || b->needs_block;
        }
    }
    return code;
}

Binding Session::fragment(View v, Context &ctx) {
    if (v.empty()) {
        expected({}, "a code fragment");
        return {};
    }
    if (at(v, 0, "meta") && at(v, 1, "::") && at(v, 2, "local") && at(v, 3, "{") &&
        matching(v, 3) + 1 == v.size())
        return substitute(v.subspan(4, v.size() - 5), ctx);
    if (at(v, 0, "(") && matching(v, 0) + 1 == v.size())
        return fragment(v.subspan(1, v.size() - 2), ctx);
    if (at(v, 0, "#") && at(v, 1, "(") && matching(v, 1) + 1 == v.size()) {
        workspace->handles();
        auto start = handles.size();
        auto result = evaluate(v.subspan(1), ctx, "meta::Code");
        if (diag.stopped())
            return {};
        auto code = read_handle(result.read(), Form::Code, v[0].site);
        code.tokens = flatten(code);
        while (handles.size() > start)
            handles.pop_back();
        return code;
    }
    bool call = v[0] == "#";
    if (call)
        v = v.subspan(1);
    if (v.empty()) {
        expected({}, "a builder or saved fragment");
        return {};
    }
    size_t n = 0;
    auto b = find(ctx, v, n);
    if (b && n == v.size()) {
        if (b->form != Form::Code) {
            diag.report(D::err_insertion_type, v[0].site, {b->type});
            return {};
        }
        if (b->id)
            state.symbols[b->id].uses.push_back(v.back().site);
        return *b;
    }
    if (call) {
        Binding result;
        Tokens ignored;
        auto consumed = resolve(v, ctx, ignored, &result);
        if (!diag.stopped() && consumed != v.size()) {
            auto target = reference(ctx, v);
            auto &registry = workspace->program.registry;
            if (!consumed && !target.offset && at(v, 1, "::") && !groups.contains(target.key) &&
                !registry.contains(target.key)) {
                diag.report(D::err_module_hidden, v[0].site, {v[0].text});
                return result;
            }
            auto known =
                registry.find(inputs.modules[target.module].name + "::" + v[target.offset].text);
            bool function =
                known != registry.end() &&
                workspace->program.symbols[known->second].kind == front::SymbolKind::Function;
            diag.report(D::err_builder_call, v[0].site,
                        {spelling(v.first(target.offset + 1)),
                         consumed   ? "unexpected tokens follow the call"
                         : function ? "it is a function, which takes no '#'"
                                    : "no such builder is visible"});
        }
        return result;
    }
    diag.report(D::err_insertion_type, v[0].site, {spelling(v)});
    return {};
}

void Session::expand_fragment(const Binding &code, View block, Context &ctx, Tokens &out,
                              const Token &site) {
    if (code.needs_block != !block.empty()) {
        diag.report(D::err_block_attachment, site.site,
                    {code.needs_block ? "expected ': { ... }'" : "this fragment takes no block"});
        return;
    }
    auto &v = code.tokens;
    for (size_t i = 0; i < v.size(); ++i) {
        auto &token = v[i];
        auto insert = [&](Token t, bool caller = false) {
            if (!caller)
                t.position = site.position ? site.position : site.site;
            // Saved code can be constructed outside a loop and inserted
            // once per round. Both paths belong to this occurrence.
            auto use = site.origin ? site.origin : ctx.origin;
            Origin inserted{site.site, t.origin ? t.origin : use, "insertion here"};
            if (t.origin && use && t.origin != use)
                inserted.alternatives.push_back(use);
            t.origin = sources.origins.add(std::move(inserted));
            out.push_back(std::move(t));
        };
        if (token == "$body") {
            for (auto &t : block)
                insert(t, true);
            continue;
        }
        if (!token.expansion) {
            insert(token);
            continue;
        }
        bool left = i && (v[i - 1] == "(" || v[i - 1] == "<" || v[i - 1] == ",");
        bool right = i + 1 < v.size() && (v[i + 1] == ")" || v[i + 1] == ">" || v[i + 1] == ",");
        if (!left || !right) {
            diag.report(D::err_list_use, token.site, {token.text, "part of an expression"})
                .note(D::note_insertion, site.site, {"fragment"});
            return;
        }
        if (token.expansion->empty()) {
            if (v[i + 1] == ",")
                ++i;
            else if (!out.empty() && out.back() == ",")
                out.pop_back();
        } else
            for (auto &t : *token.expansion)
                insert(t);
    }
}

void Session::publish_after() {
    while (!after.empty() && !diag.stopped()) {
        auto action = std::move(after.front());
        after.pop_front();
        Context ctx{action.module};
        ctx.origin = action.origin;
        ctx.allow_modules = false;
        publishing = true;
        prepare(action.items, ctx, program_tokens);
        publishing = false;
    }
}

void Session::insertion(View v, Context &ctx, Tokens &out) {
    Evaluation chain(*this);
    if (ctx.depth > request.limits.specialization_depth) {
        diag.report(D::err_eval_limit, v[0].site,
                    {"insertion depth", std::to_string(request.limits.specialization_depth)});
        return;
    }
    if (v.size() < 2) {
        expected(v[0].site, "a builder or fragment");
        return;
    }
    bool direct = at(v, 1, "meta") && at(v, 2, "::") && at(v, 4, "{");
    bool module = direct && (v[3] == "module" || v[3] == "module_before");
    Binding code;
    View block;
    if (direct) {
        if (v[3] != "local" && !module) {
            unsupported(v[3]);
            return;
        }
        if (matching(v, 4) + 1 != v.size()) {
            expected(v[4].site, "a complete braced insertion");
            return;
        }
        if (module && (ctx.compiler_body || !ctx.allow_modules || publishing)) {
            if (ctx.compiler_body)
                diag.report(D::err_module_action, v[0].site, {v[3].text});
            else
                diag.report(D::err_module_before_recursion, v[0].site);
            return;
        }
        code = substitute(v.subspan(5, v.size() - 6), ctx);
    } else {
        auto size = v.size();
        if (v.back() == ";")
            --size;
        else {
            size_t i = 1;
            while (i < v.size() && v[i] != ":") {
                if (v[i] == "(" || v[i] == "[")
                    i = matching(v, i);
                ++i;
            }
            if (!at(v, i + 1, "{") || matching(v, i + 1) + 1 != v.size()) {
                diag.report(D::err_block_attachment, v[0].site, {"expected ';' or ': { ... }'"});
                return;
            }
            size = i;
            block = v.subspan(i + 1);
        }
        code = fragment(v.first(size), ctx);
    }
    if (diag.stopped())
        return;
    Tokens expanded;
    expand_fragment(code, block, ctx, expanded, v[0]);
    if (diag.stopped())
        return;
    stop(StageStop::Kind::Insert, v[0].site);
    auto origin = sources.origins.add({v[0].site, ctx.origin, "insertion"});
    if (module) {
        if (v[3] == "module") {
            after.push_back({ctx.module, std::move(expanded), origin});
        } else {
            Context inner{ctx.module};
            inner.origin = origin;
            inner.allow_modules = false;
            inner.additions = ctx.additions;
            publishing = true;
            const auto start = order;
            prepare(expanded, inner, program_tokens);
            if (ctx.additions)
                for (auto i = start + 1; i <= order; ++i)
                    ctx.additions->insert(i);
            publishing = false;
        }
    } else {
        auto saved = ctx.origin;
        ctx.origin = origin;
        ++ctx.depth;
        prepare(expanded, ctx, out);
        --ctx.depth;
        ctx.origin = saved;
    }
}
} // namespace huc::stage

#include "huc1/Session.h"
#include <algorithm>
namespace huc::stage {
bool Session::bind_name(Context &ctx, const Token &name, bool compiler) {
    const bool module = ctx.scope == Context::Scope::Module;
    Bound prior;
    if ((!module || ctx.temporary) && ctx.names.declared_here(name.text, compiler)) {
        prior = ctx.names.binding(name.text);
        if (!compiler && !prior)
            return true; // the ordinary checker decides runtime conflicts
    } else if (module && (!ctx.temporary || !compiler)) {
        auto &m = inputs.modules[ctx.module];
        if (auto it = globals.find(m.name + "::" + name.text); it != globals.end())
            prior = it->second;
        if (!prior && (!compiler || !m.declarations.contains(name.text)))
            return true;
    } else
        return true;
    auto &e = diag.report(D::err_duplicate_name, name.site, {name.text});
    if (prior)
        e.note(D::note_declaration, prior->site, {name.text});
    else if (auto local = ctx.names.runtime(name.text))
        e.note(D::note_declaration, local->site, {name.text});
    return false;
}

void Session::block(View v, Context &parent, Tokens &out, bool outer) {
    if (v.size() < 2 || !(v.front() == "{") || v.back() != "}") {
        expected(span(v), "a statement block");
        return;
    }
    auto inner = parent;
    inner.scope = Context::Scope::Block;
    inner.concrete = false;
    if (!outer)
        inner.names.enter();
    ++inner.depth;
    auto count = frames.back().variables.size();
    out.push_back(v.front());
    prepare(v.subspan(1, v.size() - 2), inner, out);
    out.push_back(v.back());
    cleanup(inner.module, inner.names.owned());
    frames.back().variables.resize(count);
}

// Separate names, types, and expressions before substituting. Parameters
// already bind in constructor entries, even when a field, parameter and
// module compiler binding happen to have the same name.
void Session::procedure(View v, Context &parent, Tokens &out, size_t head) {
    if (!at(v, head + 1, "(")) {
        expected(v[0].site, "a parameter list");
        return;
    }
    size_t last = matching(v, head + 1);
    if (last == v.size()) {
        expected(v[head].site, "')'");
        return;
    }
    auto ctx = parent;
    ctx.names.enter();
    ctx.defer_methods = false;
    ctx.concrete = false;
    ctx.scope = Context::Scope::Block;
    if (!parent.owner.empty() || parent.temporary)
        for (auto &[key, b] : parent.names.bindings())
            if (b->id && !b->binder && !b->parameter)
                ctx.forbidden_captures.insert(b->id);
    Tokens tokens;
    append(tokens, v.first(head + 2));
    for (auto param : split(v.subspan(head + 2, last - head - 2), true)) {
        if (param.empty()) {
            expected(v[head].site, "a parameter");
            return;
        }
        if (tokens.back() != "(")
            tokens.push_back(generated(v[head], ","));
        if (param.back() == "self") {
            append(tokens, param);
            bool mut = at(param, 0, "mut") || at(param, 1, "mut");
            ctx.names.declare("self", {ctx.owner, {}, param.back().site, mut});
            if (at(param, 0, "&"))
                ctx.names.permission("self", mut);
            continue;
        }
        auto colon = std::find(param.begin(), param.end(), ":");
        if (colon == param.begin() || colon == param.end() || colon + 1 == param.end()) {
            expected(param.front().site, "a named, typed parameter");
            return;
        }
        auto &n = *(colon - 1);
        bool mut = colon - param.begin() > 1 && *(colon - 2) == "mut";
        auto pattern = View(colon + 1, param.end());
        auto first = at(pattern, 0, "mut") ? 1u : 0u;
        if (first < pattern.size()) {
            auto expansion = ctx.names.binding(pattern[first].text);
            if (expansion && expansion->form == Binding::Form::List &&
                std::all_of(pattern.begin() + first + 1, pattern.end(),
                            [](auto &t) { return t == "*"; })) {
                auto list = std::make_shared<Binding>();
                list->name = n.text;
                list->form = Binding::Form::List;
                list->site = n.site;
                if (expansion->entries.empty() && tokens.back() == ",")
                    tokens.pop_back();
                for (auto &entry : expansion->entries) {
                    if (!list->entries.empty())
                        tokens.push_back(generated(n, ","));
                    auto key = n.text + "_" + std::to_string(list->entries.size());
                    auto t = entry.type;
                    for (size_t j = first + 1; j < pattern.size(); ++j) {
                        if (t.starts_with("mut ") || t.starts_with("fn("))
                            t = "(" + t + ")";
                        t += "*";
                    }
                    if (first)
                        t = "mut " + t;
                    append(tokens, View(param.begin(), colon - 1));
                    tokens.push_back(n.spell(key));
                    tokens.push_back(*colon);
                    tokens.push_back(generated(n, t, Kind::Builtin));
                    ctx.names.parameter(key, t, n.site, mut);
                    Binding arg{Binding::Form::Parameter};
                    arg.name = key;
                    arg.type = t;
                    arg.site = n.site;
                    arg.tokens = {n.spell(key)};
                    list->entries.push_back(std::move(arg));
                }
                ctx.names.bind(n.text, std::move(list));
                continue;
            }
        }
        append(tokens, View(param.begin(), colon + 1));
        auto start = tokens.size();
        rewrite(View(colon + 1, param.end()), ctx, tokens);
        if (diag.stopped())
            return;
        auto t = canonical(compact(View(tokens).subspan(start)));
        ctx.names.parameter(n.text, t, n.site, mut);
    }
    tokens.push_back(v[last]);
    auto brace = std::find(v.begin() + last + 1, v.end(), "{");
    auto suffix = View(v.begin() + last + 1, brace);
    // Later the body is gone, and a message would name a sign that nobody wrote.
    if (brace != v.end() && v[head] != "init" && !at(suffix, 0, "->")) {
        expected(v, last + 1, "'->' and a result type");
        return;
    }
    auto separate = parent.defer_methods && !parent.after_layout &&
                    parent.scope == Context::Scope::Structure && brace == v.end() &&
                    std::none_of(v.begin(), v.begin() + head,
                                 [](auto &a) { return a == "fieldwise" || a == "abstract"; });
    if (separate || (brace != v.end() &&
                     (parent.defer_methods || (!parent.compiler_body && !parent.saved_body)))) {
        auto saved = parent;
        saved.defer_methods = false;
        saved.after_layout = false;
        saved.saved_body = true;
        saved.compiler_body = false;
        saved.ports = nullptr;
        saved.builder = false;
        if (!parent.owner.empty())
            saved.scope = Context::Scope::Impl;
        Method method{Tokens(v.begin(), v.end()),
                      std::move(saved),
                      head,
                      !parent.defer_methods || parent.after_layout,
                      parent.after_layout,
                      parent.scope == Context::Scope::Structure && brace != v.end()};
        if (parent.defer_methods) {
            auto key =
                inputs.modules[parent.module].name + "::" + parent.owner + "::" + v[head].text;
            if (v[head] == "init")
                key += compact(View(tokens).subspan(head + 1));
            if (separate)
                member_forwards[key] = methods.size() + 1;
            else if (parent.scope == Context::Scope::Impl) {
                if (auto previous = member_forwards.extract(key); previous) {
                    methods.at(previous.mapped() - 1) = std::move(method);
                    return;
                }
            }
        }
        methods.push_back(std::move(method));
        tokens[head].recipe = methods.size();
    }
    if (parent.defer_methods && brace != v.end()) {
        // A constructor's entries belong to its body. Its signature can
        // be checked now even when an entry needs the completed owner.
        if (at(suffix, 0, "->")) {
            tokens.push_back(suffix.front());
            rewrite(suffix.subspan(1), ctx, tokens);
        }
        if (diag.stopped())
            return;
        tokens.push_back(generated(v[head], ";"));
        append(out, tokens);
        return;
    }
    if (at(suffix, 0, ":")) {
        tokens.push_back(suffix[0]);
        for (auto entry : expressions(suffix.subspan(1), ctx)) {
            if (entry.empty())
                continue;
            if (tokens.back() != ":")
                tokens.push_back(generated(entry[0], ","));
            if (at(entry, 1, "=")) {
                append(tokens, entry.first(2));
                entry = entry.subspan(2);
            }
            rewrite(entry, ctx, tokens);
        }
    } else {
        if (at(suffix, 0, "->")) {
            tokens.push_back(suffix.front());
            suffix = suffix.subspan(1);
        }
        rewrite(suffix, ctx, tokens);
    }
    if (brace != v.end() && !diag.stopped()) {
        auto name = v[head].text;
        enter(CompilerFrame::Kind::Preparation,
              display_names.contains(name) ? display_names.at(name) : name, v[head].site,
              v[head].site, ctx.origin, visible_values(ctx));
        block(View(brace, v.end()), ctx, tokens, true);
        leave(v.back().site);
    }
    append(out, tokens);
}

void Session::for_loop(View v, Context &parent, Tokens &out) {
    size_t open = 1;
    if (at(v, 1, "["))
        open = matching(v, 1) + 1;
    auto close = matching(v, open);
    if (!at(v, open, "(") || !at(v, close + 1, "{")) {
        diag.report(D::err_for_header, v[0].site);
        return;
    }
    auto pieces = split(v.subspan(open + 1, close - open - 1), false, ";");
    if (pieces.size() != 3) {
        diag.report(D::err_for_header, v[0].site);
        return;
    }
    auto loop = parent;
    loop.names.enter();
    rewrite(v.first(open + 1), loop, out);
    if (at(pieces[0], 0, "let"))
        item(v.subspan(open + 1, pieces[0].size() + 1), loop, out);
    else {
        rewrite(pieces[0], loop, out);
        out.push_back(generated(v[0], ";"));
    }
    rewrite(pieces[1], loop, out);
    out.push_back(generated(v[0], ";"));
    rewrite(pieces[2], loop, out);
    out.push_back(v[close]);
    block(v.subspan(close + 1), loop, out);
}
} // namespace huc::stage

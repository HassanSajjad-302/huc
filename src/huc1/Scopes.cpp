#include "huc1/Session.h"
#include <algorithm>
namespace huc::stage {
bool Session::bind_name(Context &ctx, const Token &name, bool compiler) {
    auto &m = inputs.modules[ctx.module];
    auto global = m.name + "::" + name.text;
    auto &locals = ctx.current_scope;
    bool module = ctx.scope == Context::Scope::Module && !ctx.temporary;
    auto prior = module ? globals.find(global) : ctx.locals.find(name.text);
    bool has_compiler = prior != (module ? globals.end() : ctx.locals.end());
    if ((module && (has_compiler || (compiler && m.declarations.contains(name.text)))) ||
        (!module && locals.contains(name.text) && (compiler || has_compiler))) {
        auto &e = diag.report(D::err_duplicate_name, name.site, {name.text});
        if (has_compiler)
            e.note(D::note_declaration, prior->second->site, {name.text});
        else if (ctx.local_sites.contains(name.text))
            e.note(D::note_declaration, ctx.local_sites.at(name.text), {name.text});
        return false;
    }
    if (!module)
        locals.insert(name.text);
    return true;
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
        inner.current_scope.clear();
    ++inner.depth;
    auto count = frames.back().variables.size();
    out.push_back(v.front());
    prepare(v.subspan(1, v.size() - 2), inner, out);
    out.push_back(v.back());
    cleanup(inner.module, inner.owned, parent.owned.size());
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
    ctx.current_scope.clear();
    ctx.defer_methods = false;
    ctx.concrete = false;
    ctx.scope = Context::Scope::Block;
    if (!parent.owner.empty() || parent.temporary)
        for (auto &[key, b] : parent.locals)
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
            ctx.runtime["self"] = {ctx.owner};
            if (at(param, 0, "&"))
                ctx.permissions["self"] = at(param, 1, "mut");
            if (at(param, 0, "mut") || at(param, 1, "mut"))
                ctx.mutable_names["self"] = param.back().site;
            ctx.current_scope.insert("self");
            continue;
        }
        auto colon = std::find(param.begin(), param.end(), ":");
        if (colon == param.begin() || colon == param.end() || colon + 1 == param.end()) {
            expected(param.front().site, "a named, typed parameter");
            return;
        }
        auto &n = *(colon - 1);
        auto pattern = View(colon + 1, param.end());
        auto first = at(pattern, 0, "mut") ? 1u : 0u;
        if (first < pattern.size()) {
            auto it = ctx.locals.find(pattern[first].text);
            if (it != ctx.locals.end() && it->second->form == Binding::Form::List &&
                std::all_of(pattern.begin() + first + 1, pattern.end(),
                            [](auto &t) { return t == "*"; })) {
                auto list = std::make_shared<Binding>();
                list->name = n.text;
                list->form = Binding::Form::List;
                list->site = n.site;
                if (it->second->entries.empty() && tokens.back() == ",")
                    tokens.pop_back();
                for (auto &entry : it->second->entries) {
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
                    ctx.runtime[key] = {t};
                    ctx.local_sites[key] = n.site;
                    ctx.current_scope.insert(key);
                    if (t.ends_with("*"))
                        ctx.permissions[key] = t.starts_with("mut ");
                    Binding arg{Binding::Form::Parameter};
                    arg.name = key;
                    arg.type = t;
                    arg.site = n.site;
                    arg.tokens = {n.spell(key)};
                    list->entries.push_back(std::move(arg));
                }
                ctx.locals[n.text] = std::move(list);
                continue;
            }
        }
        append(tokens, View(param.begin(), colon + 1));
        auto start = tokens.size();
        rewrite(View(colon + 1, param.end()), ctx, tokens);
        if (diag.stopped())
            return;
        auto t = canonical(compact(View(tokens).subspan(start)));
        ctx.runtime[n.text] = {t};
        ctx.local_sites[n.text] = n.site;
        ctx.current_scope.insert(n.text);
        if (colon - param.begin() > 1 && *(colon - 2) == "mut")
            ctx.mutable_names[n.text] = n.site;
        if (t.ends_with('*') && !(at(View(colon + 1, param.end()), 1, "<")))
            ctx.permissions[n.text] = t.starts_with("mut ");
    }
    tokens.push_back(v[last]);
    auto brace = std::find(v.begin() + last + 1, v.end(), "{");
    auto suffix = View(v.begin() + last + 1, brace);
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
    loop.current_scope.clear();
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

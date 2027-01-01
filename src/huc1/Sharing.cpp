#include "huc1/Workspace.h"
#include <algorithm>

namespace huc::stage {
namespace {
size_t name_index(View words) {
    size_t i = at(words, 0, "pub") ? 1 : 0;
    if (!(at(words, i, "fn") || at(words, i, "fn1") || at(words, i, "let") ||
          at(words, i, "let1") || at(words, i, "struct") || at(words, i, "type") ||
          at(words, i, "union") || at(words, i, "enum")))
        return words.size();
    ++i;
    if (at(words, i, "["))
        i = matching(words, i) + 1;
    if (at(words, i, "mut"))
        ++i;
    return i;
}
} // namespace

void Session::check_position(const Shared &decl) {
    auto origin = decl.sites.front();
    auto line = sources[origin.file].locate(origin.begin).line;
    for (auto site : decl.sites) {
        bool file_diff =
            decl.reads_file && sources[origin.file].logical_name != sources[site.file].logical_name;
        bool line_diff = decl.reads_line && sources[site.file].locate(site.begin).line != line;
        if (file_diff || line_diff) {
            diag.report(D::err_generated_position, site,
                        {decl.name, file_diff ? "source_file" : "source_line"})
                .note(D::note_insertion, origin, {decl.name});
            return;
        }
    }
}
void Session::check_position(const Token &t) {
    if (!t.position)
        return;
    for (auto id = t.origin; id; id = sources.origins[id].parent) {
        auto found = generated_origins.find(id);
        if (found == generated_origins.end())
            continue;
        auto &decl = *found->second;
        decl.reads_file |= t == "source_file";
        decl.reads_line |= t == "source_line";
        check_position(decl);
        if (diag.stopped())
            return;
    }
}

// Compare the declaration at publication, before executing its body.
// Position sensitivity is discovered lazily, including in deferred code.
bool Session::shared(View v, const Context &ctx) {
    if (ctx.scope != Context::Scope::Module)
        return false;
    auto head = name_index(v);
    if (head >= v.size())
        return false;
    auto &name = v[head];
    auto &word = v[at(v, 0, "pub") ? 1 : 0];
    auto key = inputs.modules[ctx.module].name + "::" + name.text;
    if (word == "fn1")
        key = "#" + key;
    if (word == "fn" && at(v, head + 1, "(")) {
        auto end = matching(v, head + 1);
        if (end == v.size())
            return false;
        std::string signature = "(";
        for (auto param : split(v.subspan(head + 2, end - head - 2), true)) {
            auto colon = std::find(param.begin(), param.end(), ":");
            if (colon == param.end())
                return false;
            signature += canonical(compact(View(colon + 1, param.end()))) + ",";
        }
        // Earlier published calls keep their binding. Only a later
        // signature needs a distinct spelling and overload selection.
        if (auto it = groups.find(key); it != groups.end() && !it->second.definitions.empty()) {
            auto &first = it->second.definitions.front();
            std::string prior = "(";
            for (auto &p : first.parameters)
                prior += canonical(compact(p.type)) + ",";
            if (prior != signature)
                inputs.modules[ctx.module].overloaded.insert(name.text);
        }
        key += signature + ")";
    }
    if (word == "fn" || word == "fn1" || word == "struct" || word == "union")
        if (v.back() == ";" && !at(v, v.size() - 2, "}"))
            key += "#forward";
    // Each specialization of a family is a declaration of its own.
    if (at(v, head + 1, "<")) {
        auto end = matching(v, head + 1);
        if (at(v, end + 1, "<")) {
            auto stop = matching(v, end + 1);
            if (stop < v.size())
                key += compact(v.subspan(end + 1, stop - end));
        }
    }
    auto [it, fresh] = generated_items.try_emplace(key);
    auto &prior = it->second;
    auto site = v.front().position;
    if (fresh) {
        prior.source = ctx.source();
        prior.name = name.text;
        prior.words.assign(v.begin(), v.end());
        prior.first_order = order + 1;
        prior.sites.push_back(site);
        for (auto &token : v)
            if (token.origin)
                generated_origins.emplace(token.origin, &prior);
        return false;
    }
    auto equivalent = [&](size_t i) {
        auto &a = v[i];
        auto &b = prior.words[i];
        if (a.text != b.text || a.kind != b.kind || a.bound != b.bound ||
            a.materialized != b.materialized)
            return false;
        if (i && a.adjacent != b.adjacent) {
            auto &prev = v[i - 1];
            if ((a == "?" && prev == "mut") ||
                ((a == "<" || a == ">" || a == "=") && (prev == "<" || prev == ">")))
                return false;
        }
        if (!a.substitution || !b.substitution)
            return !a.substitution && !b.substitution;
        auto &x = substitutions[a.substitution], &y = substitutions[b.substitution];
        return x.identity == y.identity && x.form == y.form && x.read().bytes == y.read().bytes &&
               x.read().pointers == y.read().pointers && x.read().members == y.read().members;
    };
    bool matches = word != "let1" && prior.source == ctx.source() && prior.words.size() == v.size();
    for (size_t i = 0; matches && i < v.size(); ++i)
        matches = equivalent(i);
    if (!matches) {
        diag.report(D::err_generated_duplicate, site, {name.text})
            .note(D::note_insertion, prior.sites.front(), {name.text})
            .note(D::note_declaration, name.site, {name.text});
        return true;
    }
    prior.sites.push_back(site);
    check_position(prior);
    if (ctx.additions)
        ctx.additions->insert(prior.first_order);
    for (size_t i = 0; i < v.size(); ++i) {
        auto first = prior.words[i].origin;
        if (first && v[i].origin && first != v[i].origin) {
            auto &also = sources.origins[first].alternatives;
            if (also.empty() || also.back() != v[i].origin)
                also.push_back(v[i].origin);
        }
    }
    return true;
}

bool Session::pending_name(View v, const Context &ctx) {
    if (v.empty() || ctx.local_at(v))
        return false;
    auto ref = reference(ctx, v);
    auto &name = v[ref.offset];
    auto &m = inputs.modules[ref.module];
    if (m.declarations.contains(name.text) || groups.contains(ref.key))
        return false;
    for (auto &action : after) {
        if (action.module != ref.module)
            continue;
        View rest = action.items;
        while (!rest.empty()) {
            auto next = next_item(rest);
            auto item = rest.first(next);
            auto head = name_index(item);
            if (at(item, head, name.text)) {
                diag.report(D::err_pending_output, name.site, {name.text})
                    .note(D::note_insertion, sources.origins[action.origin].site, {name.text});
                return true;
            }
            rest = rest.subspan(next);
        }
    }
    return false;
}
} // namespace huc::stage

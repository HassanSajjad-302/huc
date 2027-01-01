#include "huc1/Workspace.h"
#include <algorithm>
#include <cctype>

namespace huc::stage {
namespace {
bool word(unsigned char c) {
    return std::isalnum(c) || c == '_';
}
size_t name_after(View v, size_t keyword) {
    auto i = keyword + 1;
    if (at(v, i, "["))
        i = matching(v, i) + 1;
    if (at(v, i, "mut"))
        ++i;
    return i;
}
} // namespace

std::string compact(View v) {
    std::string s;
    for (auto &t : v) {
        if (!s.empty() && !t.text.empty() && word(s.back()) && word(t.text[0]))
            s += " ";
        s += t.text;
    }
    return s;
}

std::string canonical(std::string s) {
    for (size_t i = 0; i < s.size();) {
        if (!word(s[i])) {
            ++i;
            continue;
        }
        auto begin = i;
        while (i < s.size() && word(s[i]))
            ++i;
        auto part = s.substr(begin, i - begin);
        if (part == "usize" || part == "isize") {
            s.replace(begin, i - begin, part[0] == 'u' ? "u64" : "i64");
            i = begin + 3;
        }
    }
    return s;
}

std::string signature(const std::vector<std::string> &types, const std::string &result) {
    std::string s = "fn(";
    for (size_t i = 0; i < types.size(); ++i) {
        if (i)
            s += ",";
        s += types[i];
    }
    return s + ")->" + result;
}
std::string Instance::signature() const {
    return stage::signature(parameters, result);
}

std::vector<std::string> components(std::string_view s) {
    std::vector<std::string> out;
    unsigned depth = 0;
    size_t start = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '(' || s[i] == '[' || s[i] == '<')
            ++depth;
        else if ((s[i] == ')' || s[i] == ']' || (s[i] == '>' && i && s[i - 1] != '-')) && depth)
            --depth;
        else if (!depth && s[i] == ',') {
            out.emplace_back(s.substr(start, i - start));
            start = i + 1;
        }
    }
    if (start < s.size())
        out.emplace_back(s.substr(start));
    return out;
}

std::string pointee(std::string_view s) {
    if (!s.ends_with('*'))
        return {};
    s.remove_suffix(1);
    if (s.starts_with("mut "))
        s.remove_prefix(4);
    if (s.starts_with('(') && s.ends_with(')')) {
        s.remove_prefix(1);
        s.remove_suffix(1);
    }
    return std::string(s);
}

void Session::index(Module &m) {
    // Count only names to decide whether concrete output needs distinct
    // overload spellings. Lookup still sees declarations in source order.
    std::map<std::string, std::set<std::string>> signatures;
    auto scan = [&](auto &self, View rest, std::string owner) -> void {
        while (!rest.empty()) {
            auto n = next_item(rest);
            auto v = rest.first(n);
            rest = rest.subspan(n);
            auto k = at(v, 0, "pub") ? 1u : 0u;
            auto i = name_after(v, k);
            if (i >= v.size())
                continue;
            if (owner.empty() && (at(v, k, "struct") || at(v, k, "impl"))) {
                auto brace = std::find(v.begin() + i, v.end(), "{");
                if (brace != v.end() && v.back() == "}")
                    self(self, View(brace + 1, v.end() - 1), v[i].text + "::");
                continue;
            }
            if (!owner.empty() && at(v, k, "fn") && at(v, i + 1, "<"))
                method_names.insert(v[i].text);
            if (!at(v, k, "fn") || !at(v, i + 1, "(") || v[i] == "init" || v[i] == "copy" ||
                v[i] == "drop")
                continue;
            auto e = matching(v, i + 1);
            if (e >= v.size())
                continue;
            std::string sig;
            for (auto arg : split(v.subspan(i + 2, e - i - 2), true)) {
                auto colon = std::find(arg.begin(), arg.end(), ":");
                if (colon != arg.end())
                    sig += compact(View(colon + 1, arg.end())) + ";";
                else if (!arg.empty() && arg.back() == "self")
                    sig += compact(arg) + ";";
            }
            auto name = owner + v[i].text;
            auto &set = signatures[name];
            set.insert(sig);
            if (set.size() > 1) {
                m.overloaded.insert(name);
                if (!owner.empty())
                    method_names.insert(v[i].text);
            }
        }
    };
    scan(scan, m.items, {});
}

Reference Session::reference(const Context &ctx, View v) const {
    auto &m = inputs.modules[ctx.module];
    Reference ref{m.id, 0, {}};
    auto &file = inputs.modules[ctx.source()];
    if (v.empty())
        return ref;
    if (auto it = ctx.locals.find(v.front().text);
        it != ctx.locals.end() && it->second->form == Binding::Form::Family && at(v, 1, "<")) {
        auto &key = it->second->type;
        return {inputs.names.at(key.substr(0, key.rfind("::"))), 0, key};
    }
    if (v.size() > 2 && v[1] == "::") {
        if (auto a = file.aliases.find(v.front().text); a != file.aliases.end()) {
            ref.module = a->second;
            ref.offset = 2;
        } else {
            std::string path = v[0].text;
            for (size_t i = 1; at(v, i, "::") && i + 1 < v.size(); i += 2) {
                if (auto it = inputs.names.find(path); it != inputs.names.end()) {
                    ref.module = it->second;
                    ref.offset = i + 1;
                }
                path += "." + v[i + 1].text;
            }
        }
    }
    ref.key = inputs.modules[ref.module].name + "::" + v[ref.offset].text;
    if (!ref.offset && ctx.variable_families.contains(v[0].text))
        ref.key = ctx.variable_families.at(v[0].text);
    if (at(v, ref.offset + 1, "::") && ref.offset + 2 < v.size()) {
        auto method = ref.key + "::" + v[ref.offset + 2].text;
        if (groups.contains(method)) {
            ref.key = method;
            ref.offset += 2;
        }
    }
    return ref;
}

// Each declaration owns its token ranges. No syntax or semantic slot is
// reused between different requests, even for two calls of the same builder.
bool Session::define(View v, Context &ctx, size_t head, Tokens &out) {
    size_t k = at(v, 0, "pub") ? 1 : 0;
    auto &m = inputs.modules[ctx.module];
    if (head >= v.size() || ctx.concrete)
        return false;
    auto &name = v[head];
    bool builder = at(v, k, "fn1"), function = at(v, k, "fn") || builder;
    bool generic = at(v, head + 1, "<") || builder;
    if (!generic && !function)
        return false;
    if (generic && ((builder && ctx.scope != Context::Scope::Module) ||
                    ((v[k] == "struct" || v[k] == "impl") && ctx.scope != Context::Scope::Module) ||
                    (v[k] == "fn" && ctx.scope == Context::Scope::Block) ||
                    (v[k] == "let" && ctx.scope != Context::Scope::Module &&
                     ctx.scope != Context::Scope::Block))) {
        diag.report(
            D::err_family_scope, name.site,
            {v[k].text, ctx.scope == Context::Scope::Block ? "a function" : "a type or impl"});
        return true;
    }
    auto owner = ctx.owner;
    if (auto it = instances.find(owner); it != instances.end()) {
        auto &family = it->second.family;
        owner = family.substr(family.rfind("::") + 2);
    }
    bool overloaded = m.overloaded.contains(owner.empty() ? name.text : owner + "::" + name.text);
    if (function && (generic || overloaded) &&
        std::find(v.begin(), v.begin() + head, "export") != v.begin() + head) {
        diag.report(D::err_generic_export, name.site, {name.text});
        return true;
    }
    if (function && !ctx.owner.empty() && name != "init" && name != "copy" && name != "drop") {
        auto [it, fresh] = method_kinds.try_emplace(m.name + "::" + ctx.owner + "::" + name.text,
                                                    generic, name.site);
        if (!fresh && it->second.first != generic) {
            diag.report(D::err_family_name, name.site, {name.text})
                .note(D::note_declaration, it->second.second, {name.text});
            return true;
        }
    }
    if (ctx.scope != Context::Scope::Module && !generic &&
        !(function && overloaded && !ctx.owner.empty()))
        return false;
    if (!owner.empty() && (overloaded || generic) &&
        std::any_of(v.begin(), v.begin() + head,
                    [](auto &t) { return t == "virtual" || t == "abstract" || t == "override"; })) {
        diag.report(D::err_virtual_family, name.site, {name.text});
        return true;
    }
    if (!function && !at(v, k, "struct") && !at(v, k, "impl") && !at(v, k, "let"))
        return false;
    Definition f;
    f.order = ++order;
    f.name = name;
    f.kind = v[k].text;
    f.generic = generic;
    f.published = k != 0;
    f.module = m.id;
    f.author = ctx.source();
    f.position = ctx.definition.unit ? ctx.definition : workspace->position(ctx.source());
    f.owner = ctx.owner;
    f.enclosing = ctx.locals;
    f.forward = v.back() == ";" && !at(v, v.size() - 2, "}");
    auto key = m.name + "::" + (ctx.owner.empty() ? "" : ctx.owner + "::") + name.text;
    if (builder)
        key = "#" + key;
    append(f.prefix, v.first(head));
    size_t i = head + 1;
    auto parameters = [&](View header, std::vector<Parameter> &dest, bool angle) {
        for (auto entry : split(header, true)) {
            if (entry.empty()) {
                expected(name.site, "a parameter");
                return;
            }
            auto colon = std::find(entry.begin(), entry.end(), ":");
            Parameter param;
            if (colon == entry.end() && !angle && entry.back() == "self") {
                param.name = entry.back();
                append(param.prefix, entry.first(entry.size() - 1));
            } else {
                if (colon == entry.begin() || colon == entry.end() || colon + 1 == entry.end()) {
                    diag.report(D::err_family_header, name.site, {name.text});
                    return;
                }
                param.name = *(colon - 1);
                append(param.prefix, View(entry.begin(), colon - 1));
                append(param.type, View(colon + 1, entry.end()));
            }
            if (angle && !dest.empty() && compact(dest.back().type) == "meta::Args") {
                diag.report(D::err_binder, dest.back().name.site,
                            {dest.back().name.text, "only the last binder may be a list"});
                return;
            }
            dest.push_back(std::move(param));
        }
    };
    auto group = [&](std::string_view open) {
        if (!at(v, i, open)) {
            expected(v, i, "'" + std::string(open) + "'");
            return View{};
        }
        auto last = matching(v, i);
        if (last >= v.size()) {
            diag.report(D::err_deferred_delimiter, name.site, {"header"});
            return View{};
        }
        auto body = v.subspan(i + 1, last - i - 1);
        i = last + 1;
        return body;
    };
    if (at(v, i, "<")) {
        parameters(group("<"), f.binders, true);
        if (at(v, i, "<")) {
            f.pattern = true;
            append(f.angles, group("<"));
        }
    }
    if (function)
        parameters(group("("), f.parameters, false);
    if (diag.stopped())
        return true;
    if (function && !builder) {
        if (!at(v, i, "->")) {
            expected(v, i, "'->' and a result type");
            return true;
        }
        ++i;
    }
    auto begin = i;
    while (i < v.size() && v[i] != "{" && v[i] != ";")
        ++i;
    if (i == v.size()) {
        expected(name.site, "a body or forward declaration");
        return true;
    }
    append(f.result, v.subspan(begin, i - begin));
    if (builder && !f.result.empty()) {
        diag.report(D::err_builder_header, name.site, {name.text, "the result is implicit"});
        return true;
    }
    if (v[i] == "{") {
        auto last = matching(v, i);
        if (last == v.size()) {
            diag.report(D::err_deferred_delimiter, name.site, {"body"});
            return true;
        }
        append(f.body, v.subspan(i, last - i + 1));
    }
    if (!valid_header(f))
        return true;
    if (f.kind == "let" && ctx.scope == Context::Scope::Block) {
        if (f.pattern && ctx.variable_families.contains(name.text))
            key = ctx.variable_families[name.text];
        else {
            key += "#local" + std::to_string(f.order);
            ctx.variable_families[name.text] = key;
        }
        if (!f.pattern) {
            f.local_output = std::make_shared<Tokens>();
            auto anchor = generated(name, "");
            anchor.expansion = f.local_output;
            out.push_back(anchor);
        } else if (groups.contains(key) && !groups.at(key).definitions.empty())
            f.local_output = groups.at(key).definitions.front().local_output;
    }
    auto &set = groups[key];
    if (ctx.author && ctx.scope == Context::Scope::Module) {
        if (!f.pattern || set.definitions.empty() || !set.definitions.front().generic) {
            diag.report(D::err_specialization_header, name.site,
                        {name.text, "expected a specialization of a visible family"});
            return true;
        }
        auto &family = set.definitions.front();
        if (!family.published || !owns(f)) {
            diag.report(D::err_specialization_owner, name.site, {name.text, compact(f.angles)})
                .note(D::note_declaration, family.name.site, {name.text});
            return true;
        }
        f.published = family.published;
        if (f.published && f.kind != "impl")
            f.prefix.insert(f.prefix.begin(), generated(name, "pub", Kind::Keyword));
    }
    if (f.kind == "impl") {
        implementation(std::move(f), set);
        return true;
    }
    if (f.pattern && set.definitions.empty()) {
        diag.report(D::err_specialization_header, name.site, {name.text, "no primary declaration"});
        return true;
    }
    if (!set.definitions.empty() && set.definitions.front().generic != generic) {
        diag.report(D::err_family_name, name.site, {name.text})
            .note(D::note_declaration, set.definitions.front().name.site, {name.text});
        return true;
    }
    auto kind = builder              ? StageSymbol::Kind::Builder
                : function           ? StageSymbol::Kind::Function
                : f.kind == "struct" ? StageSymbol::Kind::Type
                                     : StageSymbol::Kind::Global;
    f.id = declare(kind, name);
    if (!ctx.owner.empty() && f.kind == "fn") {
        f.kind = "method";
        method_names.insert(name.text);
    }
    if (generic && !f.pattern && !set.definitions.empty()) {
        auto &decl = set.definitions.front();
        if (decl.forward) {
            complete_forward(decl, std::move(f));
            return true;
        }
        diag.report(D::err_duplicate_name, name.site, {name.text})
            .note(D::note_declaration, decl.name.site, {name.text});
        return true;
    }
    if (f.pattern) {
        check_late(set, f);
        if (diag.stopped())
            return true;
    }
    auto &def = set.definitions.emplace_back(std::move(f));
    if (ctx.scope == Context::Scope::Module && !def.pattern)
        m.declarations[name.text] = def.published;
    if (generic)
        return true;
    auto concrete = ctx;
    concrete.concrete = true;
    concrete.plain_function = true;
    Tokens decl(v.begin(), v.end());
    if (overloaded) {
        std::string sig;
        bool receiver = !def.parameters.empty() && def.parameters.front().name == "self";
        for (auto &param : def.parameters)
            if (param.name != "self")
                sig += canonical(compact(param.type)) + ",";
        for (auto &other : set.definitions) {
            if (&other == &def)
                break;
            bool previous = !other.parameters.empty() && other.parameters.front().name == "self";
            if (previous != receiver) {
                diag.report(D::err_overload_conflict, name.site,
                            {name.text, "receiver and static form"})
                    .note(D::note_declaration, other.name.site, {other.name.text});
                return true;
            }
        }
        def.concrete = name.text + "__" + foreign::Session::digest(sig).substr(0, 16);
        for (auto &prior : set.definitions) {
            if (&prior == &def)
                break;
            if (prior.concrete == def.concrete && !(prior.forward && !def.forward)) {
                diag.report(D::err_overload_conflict, name.site,
                            {name.text, "result type or receiver"})
                    .note(D::note_declaration, prior.name.site, {name.text});
                return true;
            }
        }
        decl[head].text = def.concrete;
        display_names[def.concrete] = name.text;
        decl.front().comment = "fn " + spelling(v.subspan(head, i - head));
    } else
        def.concrete = name.text;
    item(decl, concrete, out);
    return true;
}

void Session::specialize_item(View v, Context &ctx, Tokens &out) {
    if (ctx.scope != Context::Scope::Module || ctx.author || v.size() < 4) {
        diag.report(D::err_specialization_header, v.front().site,
                    {"specialize", "expected a module and one specialization"});
        return;
    }
    auto &source = inputs.modules[ctx.module];
    auto path = v[1].text;
    size_t pos = 2;
    while (at(v, pos, ".") && pos + 1 < v.size()) {
        path += "." + v[pos + 1].text;
        pos += 2;
    }
    if (!source.visible.contains(path) || path == source.name) {
        diag.report(D::err_module_hidden, v[1].site, {path});
        return;
    }
    auto decl = v.subspan(pos);
    auto head = name_after(decl, 0);
    if (decl.empty() ||
        !(decl[0] == "fn" || decl[0] == "fn1" || decl[0] == "struct" || decl[0] == "impl" ||
          decl[0] == "let") ||
        !at(decl, head + 1, "<") || !at(decl, matching(decl, head + 1) + 1, "<")) {
        diag.report(D::err_specialization_header, v.front().site,
                    {path, "expected one specialized family member"});
        return;
    }
    Context target{inputs.names.at(path)};
    target.author = source.id;
    target.origin = ctx.origin;
    target.allow_modules = false;
    define(decl, target, head, out);
}

bool Session::owns(const Definition &spec) {
    const auto &file = inputs.modules[spec.author];
    auto &p = workspace->program;
    View v = spec.angles;
    // The first pattern variable closes the ownership prefix, even if
    // it is nested or a list that could ultimately contain no elements.
    for (size_t i = 0; i < v.size(); ++i) {
        if (v[i].kind != Kind::Name)
            continue;
        if (std::any_of(spec.binders.begin(), spec.binders.end(),
                        [&](auto &arg) { return arg.name == v[i].text; }))
            return false;
        std::string name = v[i].text;
        std::string prefix;
        while (at(v, i + 1, "::") && i + 2 < v.size()) {
            if (!prefix.empty())
                prefix += ".";
            prefix += name;
            name = v[i + 2].text;
            i += 2;
        }
        if (prefix != file.name)
            continue;
        auto key = file.name + "::" + name;
        if (auto it = p.registry.find(key);
            it != p.registry.end() && p.symbols[it->second].kind == front::SymbolKind::Type)
            return true;
        auto f = groups.find(key);
        if (f != groups.end() && !f->second.definitions.empty() &&
            f->second.definitions.front().kind == "struct")
            return true;
    }
    return false;
}

void Session::emit(View tokens, ModuleId id, bool compiler_only) {
    auto &dest = compiler_only ? compiler_functions : program;
    if (id != current || compiler_only)
        append(dest, inputs.modules[id].header);
    append(dest, tokens);
    if (id != current || compiler_only)
        append(dest, inputs.modules[current].header);
}
} // namespace huc::stage

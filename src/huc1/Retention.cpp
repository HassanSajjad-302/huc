#include "huc1/Workspace.h"
#include <algorithm>

namespace huc::stage {
using front::SymbolId;
using front::SymbolKind;
using syntax::Decl;

void Workspace::require(Requirements &initial) {
    std::deque<Requirements *> pending{&initial};
    while (!pending.empty()) {
        auto &next = *pending.front();
        pending.pop_front();
        retain_c |= next.c_library;
        for (auto decl : next.declarations)
            omitted.erase(decl);
        for (auto id : next.references) {
            if (!id || !retained.insert(id).second)
                continue;
            session.request_method(id);
            if (auto it = needs.find(id); it != needs.end())
                pending.push_back(&it->second);
        }
    }
}

// A compiler call and a program call can share a checked type. Only the
// latter requests its program dependencies. Keep a method's signature
// dependencies separate so that an unused method cannot pull in a library.
void Workspace::track(syntax::DeclId id, size_t first_symbol, size_t first_reference,
                      uint32_t expr_begin, uint32_t expr_end) {
    auto &d = program.tree.decls[id];
    bool standard = space == "std";
    if (d.kind == Decl::Foreign) {
        if (standard)
            library_c.push_back(id);
        return;
    }
    SymbolId key;
    if ((d.kind == Decl::Structure && !d.forward &&
         (standard || session.instances.contains(d.name.text))) ||
        (d.kind == Decl::Function && standard) ||
        (d.kind == Decl::Alias && generated_aliases.contains(d.name.text)))
        key = program.binding(id);
    if (d.kind == Decl::Impl && !d.members.empty() &&
        std::all_of(d.members.begin(), d.members.end(),
                    [&](auto m) { return program.tree.decls[m].deferred; }))
        key = program.registry.at(space + "::" + d.name.text);
    Requirements root;
    auto &requirements = key ? needs[key] : root;
    if (key) {
        requirements.declarations.push_back(id);
        omitted.insert(id);
    }
    auto add = [&](Requirements &to, SymbolId sym) {
        if (!sym)
            return;
        auto &s = program.symbols[sym];
        if (standard && s.foreign)
            to.c_library = true;
        if (s.owner && program.types[s.owner].declaration)
            to.references.push_back(program.types[s.owner].declaration);
        if (s.kind == SymbolKind::Function || s.is_type())
            to.references.push_back(sym);
    };
    auto defaults = [&](front::TypeId type) {
        while (program.types[type].kind == front::Kind::Array)
            type = program.types[type].element;
        if (auto init = program.default_init(type))
            add(requirements, init);
    };
    std::map<uint32_t, syntax::DeclId> delayed;
    if (d.kind == Decl::Structure || d.kind == Decl::Impl)
        for (auto m : d.members) {
            auto &node = program.tree.decls[m];
            auto sym = program.binding(m);
            if (node.deferred) {
                delayed[node.span.begin] = m;
                if (node.kind == Decl::Drop || node.kind == Decl::Copy ||
                    program.symbols[sym].slot >= 0)
                    add(requirements, sym);
            }
            if (node.kind == Decl::Constructor) {
                auto &s = program.symbols[sym];
                for (auto &init : s.initializers)
                    if (!init.value && !init.parameter) {
                        if (!init.field)
                            defaults(program.types[s.owner].base);
                        else if (!program.symbols[init.field].attrs.noinit)
                            defaults(program.symbols[init.field].type);
                    }
            }
        }
    auto owner = [&](Span site) -> Requirements & {
        auto i = delayed.upper_bound(site.begin);
        if (i != delayed.begin()) {
            auto m = std::prev(i)->second;
            if (site.end <= program.tree.decls[m].span.end)
                return needs[program.binding(m)];
        }
        return requirements;
    };
    for (size_t i = first_reference; i < program.references.size(); ++i) {
        auto &ref = program.references[i];
        if (ref.declaration || ref.span.file != d.span.file)
            continue;
        auto &edge = owner(ref.span);
        auto &target = program.symbols[ref.symbol];
        if (generated_aliases.contains(target.name) && !generated_aliases.contains(d.name.text)) {
            auto it = layout_aliases.find({space, target.type});
            if (it != layout_aliases.end()) {
                auto declaration = id;
                if (&edge != &requirements) {
                    auto member = delayed.upper_bound(ref.span.begin);
                    if (member != delayed.begin())
                        declaration = std::prev(member)->second;
                }
                it->second.mentions.push_back(declaration);
            }
        }
        add(edge, ref.symbol);
        if (auto r = reservations.find(ref.symbol);
            r != reservations.end() && !program.types[program.symbols[ref.symbol].type].complete)
            edge.declarations.push_back(r->second);
    }
    for (auto n = expr_begin; n < expr_end; ++n) {
        auto &expr = program.exprs[n];
        if (expr.checked && expr.symbol)
            add(requirements, expr.symbol);
        if (expr.op == front::Op::Take)
            defaults(expr.type);
    }
    for (size_t i = first_symbol; i < program.symbols.size(); ++i) {
        auto &s = program.symbols[SymbolId{static_cast<uint32_t>(i)}];
        if (s.span.file == d.span.file &&
            (s.kind == SymbolKind::Local || s.kind == SymbolKind::Global) && !s.attrs.noinit &&
            s.declaration && !program.tree.decls[s.declaration].value)
            defaults(s.type);
    }
    for (auto type : queried_layouts)
        if (auto it = layout_aliases.find({space, type}); it != layout_aliases.end())
            it->second.uses.push_back(id);
    if (!key || retained.contains(key))
        require(requirements);
}
// Most receivers mention the qualified alias in a signature or a
// field. A third section may see only Box<T>, then read a field of T.
// Retain the local alias there before the first use of its layout.
void Workspace::select_layouts() {
    auto visible = [&](auto id) { return !omitted.contains(id); };
    for (auto &[key, entry] : layout_aliases) {
        if (std::any_of(entry.inferred.begin(), entry.inferred.end(), visible)) {
            auto provider = alias_symbols.at(key.second);
            if (auto it = needs.find(provider); it != needs.end())
                require(it->second);
        }
        auto use = std::find_if(entry.uses.begin(), entry.uses.end(), visible);
        if (use == entry.uses.end())
            continue;
        auto name = std::find_if(entry.mentions.begin(), entry.mentions.end(), visible);
        if (name == entry.mentions.end() || *use < *name)
            if (auto it = needs.find(entry.symbol); it != needs.end())
                require(it->second);
    }
}
} // namespace huc::stage

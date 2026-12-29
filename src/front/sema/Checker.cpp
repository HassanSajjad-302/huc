#include "front/sema/Checker.h"

namespace huc::front {
using syntax::Decl;

void check(Program &p, Sources &src, Diagnostics &d, foreign::Session &c,
           const AnalysisRequest &req) {
    p.graph = load_modules(p.tree, src, d, req);
    p.allocate_hir();
    if (d.stopped())
        return;
    Checker(p, src, d, c, req).run();
}

void Checker::run() {
    old_checked.resize(p.exprs.size());
    literals.resize(p.exprs.size());
    alias_targets.resize(tree.types.size());
    std::map<std::string, foreign::UnitId> parsed;
    using Positions = std::map<std::string, foreign::Position>;
    std::map<ModuleId, Positions> views;
    for (auto id : p.graph.order) {
        poll(req.cancellation);
        module = id;
        auto &m = p.graph.modules[id];
        space = m.name;
        // Flattened roots may interleave several namespace sections. Each
        // section continues the history of that namespace's C unit.
        std::map<std::string, foreign::Unit> units;
        std::vector<std::string> order;
        for (auto key : m.syntax.items) {
            auto &item = tree.decls[key];
            if (item.kind == Decl::Module) {
                space = item.path.str(".");
                if (!units.contains(space)) {
                    auto &unit = units[space];
                    unit.name = space;
                    unit.directory = sources[m.syntax.id].path.parent_path();
                    order.push_back(space);
                }
            }
            if (item.kind == Decl::Foreign)
                units[space].blocks.push_back(item.c_text);
        }
        auto &positions = views[id];
        const auto &record = c.options().record;
        const auto flat = id == p.graph.root && p.graph.order.size() == 1 && m.imports.empty();
        if (record) {
            // A flattened HUC0 file can put its root namespace first.
            // C units must instead be built in dependency order.
            order.clear();
            for (auto &dep : record->units) {
                if (!flat && !units.contains(dep.module))
                    continue;
                order.push_back(dep.module);
                auto &u = units[dep.module];
                u.name = dep.module;
                u.directory = dep.directory;
                if (!flat && dep.module == m.name) {
                    std::vector<foreign::Edge> edges;
                    for (auto &edge : m.imports)
                        edges.push_back({p.graph.modules[edge.module].name, edge.reexport});
                    if (edges != dep.imports) {
                        d.report(D::err_c_input_changed, {}, {m.name + " imports"});
                        return;
                    }
                }
            }
            if (order.size() != units.size()) {
                d.report(D::err_c_input_changed, {}, {m.name + " module graph"});
                return;
            }
        }
        for (auto &name : order) {
            auto &unit = units[name];
            if (record) {
                if (c.unit_count() >= record->units.size()) {
                    d.report(D::err_c_input_changed, {}, {name + " module order"});
                    return;
                }
                auto &dep = record->units[c.unit_count()];
                if (dep.module != name) {
                    d.report(D::err_c_input_changed, {}, {name + " module order"});
                    return;
                }
                for (auto &edge : dep.imports)
                    unit.imports.push_back({parsed.at(edge.module), edge.reexport, {}});
            } else
                for (auto &dep : m.imports) {
                    auto imported = p.graph.modules[dep.module].c_unit;
                    if (imported)
                        unit.imports.push_back({imported, dep.reexport, dep.site});
                }
            auto cid = c.parse(std::move(unit));
            parsed[name] = cid;
            positions[name] = {cid, 0};
            if (name == m.name)
                m.c_unit = cid;
            if (d.stopped())
                return;
        }
    }

    c.check_imports();
    if (d.stopped())
        return;
    if (c.unit_count())
        types[char_type].is_signed = c.char_is_signed();
    for (auto id : p.graph.order) {
        module = id;
        auto &m = p.graph.modules[id];
        auto &positions = views.at(id);
        space = m.name;
        for (auto key : m.syntax.items) {
            poll(req.cancellation);
            auto &item = tree.decls[key];
            if (item.kind == Decl::Module)
                space = item.path.str(".");
            auto &position = positions[space];
            if (item.kind == Decl::Foreign)
                ++position.block;
            boundary = position;
            check_next(key);
            if (d.stopped())
                return;
        }
        finish_file();
        if (d.stopped())
            return;
    }
    check_exports();
    if (req.require_entry && !p.entry)
        d.report(D::err_entry_point, {}, {p.graph.root_name});
    if (!d.stopped())
        check_global_initializers();
}

void Checker::check_next(DeclId key) {
    auto &decl = tree.decls[key];
    switch (decl.kind) {
    case Decl::Alias:
        declare(key, SymbolKind::Alias, type(decl.type));
        break;
    case Decl::Enum:
        enumeration(key);
        break;
    case Decl::Structure:
    case Decl::Union:
    case Decl::Impl:
        structure(key);
        break;
    case Decl::Function:
        add_function(key);
        break;
    case Decl::Variable:
        check_variable(key, true);
        break;
    default:
        break;
    }
}
void Checker::finish_file() {
    for (auto id : forwards) {
        auto &s = symbols[id];
        if (!s.definition) {
            d.report(D::err_missing_definition, s.span, {s.name});
            return;
        }
    }
    forwards.clear();
}

void Checker::structure(DeclId key) {
    auto &decl = tree.decls[key];
    auto qual = space + "::" + decl.name.text;
    auto found = p.registry.find(qual);
    auto id = found == p.registry.end() ? SymbolId{} : found->second;
    if (decl.kind == Decl::Impl) {
        if (id) {
            // An invalid target is still a use of the name for navigation.
            refer(decl.name.span, id);
            record_type_use(decl.name.span, symbols[id].type);
        }
        if (!id || symbols[id].kind != SymbolKind::Type || !symbols[id].definition ||
            symbols[id].module != module || types[symbols[id].type].is_union) {
            auto &msg = d.report(D::err_impl_target, decl.name.span, {decl.name.text});
            if (id) {
                auto &target = symbols[id];
                msg.note(D::note_declaration, target.span, {target.name});
                if (target.kind == SymbolKind::Alias)
                    msg.explain("name the structure or closed enum directly");
            }
            return;
        }
        owner = symbols[id].type;
        for (auto child : decl.members) {
            add_function(child, true);
            if (d.stopped())
                return;
        }
        owner = {};
        return;
    }
    const bool is_union = decl.kind == Decl::Union;
    auto attrs = attributes(decl.attributes, is_union ? On::Union : On::Structure);
    if (decl.forward && !decl.attributes.empty())
        d.report(D::err_forward_attribute, decl.attributes[0].span, {decl.attributes[0].name.text});
    if (d.stopped())
        return;
    if (id) {
        if (symbols[id].kind != SymbolKind::Type || symbols[id].definition ||
            symbols[id].module != module) {
            duplicate(decl.name, id);
            return;
        }
        if (types[symbols[id].type].is_union != is_union) {
            d.report(D::err_forward_mismatch, decl.name.span, {decl.name.text, "declaration kind"})
                .note(D::note_declaration, symbols[id].span, {decl.name.text});
            return;
        }
        if (symbols[id].published != decl.published) {
            d.report(D::err_forward_mismatch, decl.name.span, {decl.name.text, "visibility"})
                .note(D::note_declaration, symbols[id].span, {decl.name.text});
            return;
        }
        bind(key, id);
    } else {
        id = declare(key, SymbolKind::Type);
        symbols[id].type = types.record(decl.name.text, id);
        types[symbols[id].type].is_union = is_union;
    }
    if (decl.forward) {
        p.incomplete_uses.insert(decl.name.span);
        return;
    }
    symbols[id].definition = key;
    symbols[id].attrs = attrs;
    owner = symbols[id].type;
    auto &t = types[owner];
    t.inheritable = attrs.base || attrs.virtual_;
    t.dynamic = attrs.virtual_;
    t.advanced = attrs.nocopy || attrs.norelocate;
    if (!decl.path.parts.empty()) {
        auto bsym = lookup(decl.path);
        if (!bsym)
            return;
        auto b = symbols[bsym].type;
        auto &base = types[b];
        if (!symbols[bsym].is_type() || !base.declaration || b == owner || !base.inheritable ||
            !base.complete) {
            d.report(D::err_base_type, decl.path.span(),
                     {base.name, t.name, "expected a complete base or virtual structure"});
            return;
        }
        t.base = b;
        t.dynamic = base.dynamic;
        t.slots = base.slots;
        t.drop_slot = base.drop_slot;
        if (attrs.virtual_)
            d.report(D::err_hierarchy_attribute, decl.name.span, {"virtual"});
    }
    if ((t.base || attrs.base || attrs.virtual_) && attrs.pack)
        d.report(D::err_hierarchy_attribute, decl.name.span, {"pack"});
    for (auto item : decl.members) {
        if (d.stopped())
            return;
        if (tree.decls[item].kind == Decl::Field)
            add_field(item);
        else
            add_function(item);
    }
    layout_record(owner);
    if (t.copy && symbols[t.copy].attrs.fieldwise) {
        auto check = [&](TypeId type, const std::string &name) {
            if (!types[type].copyable)
                d.report(D::err_fieldwise_copy, symbols[t.copy].span, {t.name, name});
        };
        if (t.base)
            check(t.base, types[t.base].name);
        for (auto field : t.fields)
            check(symbols[field].type, symbols[field].name);
    }
    check_field_defaults();

    // Inline bodies see the completed structure, just like an immediately
    // following impl. Only initializer targets retain their source position.
    size_t preceding_fields = 0;
    for (auto item : decl.members) {
        if (d.stopped())
            return;
        if (tree.decls[item].kind == Decl::Field)
            ++preceding_fields;
        else
            check_function(item, preceding_fields);
    }
    owner = {};
}
void Checker::add_field(DeclId key) {
    auto &decl = tree.decls[key];
    auto &rec = types[owner];
    auto ft = type(decl.type, decl.name.text);
    auto field = declare(key, SymbolKind::Field, ft, owner);
    auto &s = symbols[field];
    s.attrs = attributes(decl.attributes, On::Field);
    if (s.attrs.noinit && (!s.mut || decl.value))
        d.report(D::err_noinit, s.span, {"this field"});
    if (decl.name.text != "_") {
        if (auto parent = p.member(rec.base, s.name))
            d.report(D::err_inherited_name, s.span, {s.name})
                .note(D::note_declaration, symbols[parent].span, {s.name});
        auto [i, ok] = rec.members.emplace(s.name, field);
        if (!ok)
            duplicate(decl.name, i->second);
    } else if (decl.value)
        d.report(D::err_bit_field, s.span, {s.name, "padding cannot have an initializer"});
    rec.fields.push_back(field);
    if (!require_object(ft, s.span, "field"))
        return;
    if (s.attrs.bits) {
        const auto width = *s.attrs.bits;
        const auto &t = types[ft];
        const bool integer = t.kind == Kind::Integer && ft != char_type;
        const auto limit = t.kind == Kind::Bool ? 1 : t.size * 8;
        if ((!integer && t.kind != Kind::Bool) || width > limit || (!width && s.name != "_"))
            d.report(D::err_bit_field, s.span, {s.name, "invalid field type or width"});
    } else if (s.name == "_")
        d.report(D::err_reserved_name, s.span, {"_", "a named field"});
}

// A default is an entry that several inits can share. Check it once, with
// a `self` of its own that each of them binds to its receiver.
void Checker::check_field_defaults() {
    auto &t = types[owner];
    scopes.emplace_back();
    for (auto field : t.fields) {
        if (d.stopped())
            return;
        auto value = tree.decls[symbols[field].declaration].value;
        if (!value)
            continue;
        if (!t.self) {
            auto &s = symbols[t.declaration];
            Symbol self{
                SymbolKind::Parameter, "self", s.qualified + "::self", s.span, owner, module};
            self.mut = true;
            self.receiver = Receiver::MutBorrow;
            t.self = symbols.add(std::move(self));
            local(t.self);
        }
        transfer(value, symbols[field].type);
    }
    scopes.pop_back();
}
} // namespace huc::front

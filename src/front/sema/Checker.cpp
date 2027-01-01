#include "front/sema/Checker.h"
#include "front/sema/Constants.h"
#include "llvm/ADT/ScopeExit.h"

namespace huc::front {
using syntax::Decl;

void check(Program &p, Sources &src, Diagnostics &d, foreign::Session &c,
           const AnalysisRequest &req, CheckOptions options) {
    p.graph = load_modules(p.tree, src, d, req, options.language);
    p.allocate_hir();
    if (d.stopped())
        return;
    Checker(p, src, d, c, req, options).run();
}

Preparation::Preparation(Program &p, Sources &sources, Diagnostics &d, foreign::Session &c,
                         const AnalysisRequest &request, CheckOptions opts)
    : checker_(std::make_unique<Checker>(p, sources, d, c, request, opts)) {
}
Preparation::~Preparation() = default;

void Preparation::begin(ModuleId module, std::string_view space, foreign::Position boundary) {
    auto &c = *checker_;
    auto &p = c.p;
    if (c.d.stopped())
        return;
    poll(c.req.cancellation);
    p.allocate_hir();
    c.old_checked.resize(p.exprs.size());
    c.literals.resize(p.exprs.size());
    c.alias_targets.resize(c.tree.types.size());
    c.requirements.resize(p.exprs.size());
    c.held.clear();
    c.allow_wait = false;
    c.module = module;
    c.space = space;
    c.boundary = boundary;
    c.section_positions[boundary.unit] = boundary;
}

int Preparation::rank(ExprId expr, TypeId expected, ModuleId module, std::string_view space,
                      foreign::Position pos) {
    begin(module, space, pos);
    auto &c = *checker_;
    if (c.d.stopped())
        return -1;
    c.hint(expr);
    return c.argument_rank(expr, expected);
}

std::span<const TypeId> Preparation::waiting_for(DeclId id) const {
    auto it = checker_->waiting.find(id);
    if (it == checker_->waiting.end())
        return {};
    return it->second;
}

// An open record advertises only its explicit early promises. Once
// the fields have been prepared, a property can follow them through
// unfinished layouts. Record an obligation only for the requested type.
bool Checker::early_property(TypeId type, bool copy) const {
    std::set<TypeId> active;
    auto property = [&](auto &self, TypeId id) -> bool {
        auto &t = types[id];
        if (t.complete)
            return copy ? t.copyable && !t.abstract : t.relocatable;
        if (t.kind == Kind::Array)
            return self(self, t.element);
        if (!t.declaration || t.native_union())
            return true;
        auto &decl = symbols[t.declaration];
        if (copy ? decl.attrs.nocopy : decl.attrs.norelocate)
            return false;
        if (!waiting.contains(decl.definition) || !active.insert(id).second)
            return true;
        auto pop = llvm::scope_exit([&] { active.erase(id); });
        if (copy) {
            if (t.copy && !symbols[t.copy].attrs.fieldwise)
                return true;
            if (!t.copy && (t.drop || decl.attrs.norelocate))
                return false;
        }
        if (t.base && !self(self, t.base))
            return false;
        for (auto field : t.fields)
            if (!self(self, symbols[field].type))
                return false;
        return true;
    };
    return property(property, type);
}

// Follow the failed property through the resolved layout, so the
// diagnostic points at the field that prevents a copy or relocation.
void Checker::explain_property(Diagnostic &error, TypeId type, bool copy) const {
    auto fails = [&](TypeId id) { return copy ? !types[id].copyable : !types[id].relocatable; };
    auto property = copy ? "is_copyable" : "is_relocatable";
    while (type && fails(type)) {
        auto &t = types[type];
        if (t.kind == Kind::Array) {
            type = t.element;
            continue;
        }
        if (!t.declaration || t.native_union())
            return;
        auto &decl = symbols[t.declaration];
        if (decl.attrs.norelocate || (copy && decl.attrs.nocopy)) {
            error.note(D::note_dependency, decl.span, {property, t.name});
            return;
        }
        if (copy && t.drop && !t.copy) {
            error.note(D::note_dependency, symbols[t.drop].span,
                       {t.name, "a copy method alongside drop"});
            return;
        }
        if (t.base && fails(t.base)) {
            error.note(D::note_dependency, decl.span, {t.name, types[t.base].name});
            type = t.base;
            continue;
        }
        auto it = std::find_if(t.fields.begin(), t.fields.end(),
                               [&](auto f) { return fails(symbols[f].type); });
        if (it == t.fields.end())
            return;
        auto &field = symbols[*it];
        error.note(D::note_dependency, field.span,
                   {t.name + "." + field.name, types[field.type].name});
        type = field.type;
    }
}

void Checker::prepare_record(TypeId id, Span site) {
    auto &type = types[id];
    if (!options.prepare || type.complete || type.foreign || type.kind != Kind::Record ||
        d.stopped())
        return;
    auto &active = static_cast<CheckingContext &>(*this);
    auto prior = std::exchange(active, {});
    auto restore = llvm::scope_exit([&] { active = std::move(prior); });
    options.prepare(id, site);
}

void Preparation::check(DeclId id, ModuleId module, std::string_view space,
                        foreign::Position boundary, bool external_storage, SymbolId activation,
                        bool allow_wait) {
    auto &c = *checker_;
    auto &p = c.p;
    begin(module, space, boundary);
    if (c.d.stopped())
        return;
    auto &decl = p.tree.decls[id];
    c.allow_wait = allow_wait;
    if (activation) {
        // Each execution owns its body and parameters. Its signature and
        // the type's existing dispatch table stay unchanged.
        c.owner = p.symbols[activation].owner;
        c.add_function(id, bool(c.owner), activation);
        c.owner = {};
        return;
    }
    if (external_storage && decl.kind == Decl::Function) {
        auto n = c.forwards.size();
        c.check_next(id);
        c.forwards.resize(n);
        return;
    }
    if (external_storage) {
        auto t = c.type(decl.type);
        if (!c.d.stopped())
            c.declare(id, SymbolKind::Global, t);
        return;
    }
    c.check_next(id);
    if (!c.d.stopped() && decl.kind == Decl::Variable) {
        constant::Evaluator evaluator(p, c.d, c.sources, c.req.cancellation);
        evaluator.global(p, p.binding(id), true);
    }
}

TypeId Preparation::resolve(syntax::TypeId type, ModuleId owner, std::string_view space,
                            foreign::Position pos) {
    auto &c = *checker_;
    begin(owner, space, pos);
    return c.d.stopped() ? error_type : c.type(type);
}

void Preparation::finish() {
    auto &c = *checker_;
    if (!c.d.stopped())
        c.finish_file();
    if (!c.d.stopped() && !c.early.empty()) {
        auto &[type, queries] = *c.early.begin();
        auto &t = c.types[type];
        auto &q = queries.front();
        c.d.report(D::err_incomplete_type, q.site,
                   {q.copyable ? "is_copyable" : "is_relocatable", t.name})
            .note(D::note_declaration, c.symbols[t.declaration].span, {t.name});
    }
    if (!c.d.stopped())
        c.check_exports();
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
        auto record = options.units ? options.units : c.options().record.get();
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
        section_positions.clear();
        supplied_layouts.clear();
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
            section_positions[boundary.unit] = boundary;
            check_next(key);
            if (d.stopped())
                return;
        }
        if (!options.partial)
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
    case Decl::Alias: {
        auto alias = declare(key, SymbolKind::Alias, type(decl.type));
        if (alias)
            alias_sections[alias] = boundary.unit;
        break;
    }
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
    if (waiting.erase(key)) {
        owner = symbols[p.binding(key)].type;
        for (auto field : types[owner].fields) {
            auto &s = symbols[field];
            if (!require_object(s.type, s.span, "field"))
                return;
        }
        finish_structure(key);
        return;
    }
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
    if (decl.forward)
        for (auto &attr : decl.attributes)
            if (options.language != syntax::Language::Huc1 || is_union ||
                (attr.name.text != "nocopy" && attr.name.text != "norelocate"))
                d.report(D::err_forward_attribute, attr.span, {attr.name.text});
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
        if (options.language == syntax::Language::Huc1 &&
            (symbols[id].attrs.nocopy != attrs.nocopy ||
             symbols[id].attrs.norelocate != attrs.norelocate)) {
            d.report(D::err_forward_mismatch, decl.name.span, {decl.name.text, "attributes"})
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
        symbols[id].attrs = attrs;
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
        prepare_record(b, decl.path.span());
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
    if (!held.empty()) {
        waiting.emplace(key, std::move(held));
        owner = {};
        return;
    }
    if (!d.stopped())
        finish_structure(key);
}

void Checker::finish_structure(DeclId key) {
    auto &decl = tree.decls[key];
    auto &t = types[owner];
    layout_record(owner);
    if (!d.stopped() && options.complete_structure && !t.is_union) {
        // The staging client can append declarations using resolved field
        // types. Check them through the same paths as written declarations.
        auto previous = decl.members.size();
        options.complete_structure(p, key, owner);
        p.allocate_hir();
        alias_targets.resize(tree.types.size());
        for (size_t i = previous; i < decl.members.size() && !d.stopped(); ++i)
            add_function(decl.members[i]);
        if (t.copy)
            t.copyable = true;
    }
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
    if (auto answers = early.find(owner); answers != early.end()) {
        for (auto query : answers->second) {
            bool actual = query.copyable ? t.copyable && !t.abstract : t.relocatable;
            if (query.answer != actual && !d.stopped()) {
                auto property = query.copyable ? "is_copyable" : "is_relocatable";
                auto &error = d.report(
                    D::err_early_answer, query.site,
                    {property, query.answer ? "true" : "false", t.name, actual ? "true" : "false"});
                error.note(D::note_dependency, decl.name.span, {property, t.name});
                if (!actual)
                    explain_property(error, owner, query.copyable);
            }
        }
        early.erase(answers);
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
    if (allow_wait && !types[ft].complete && !s.attrs.bits) {
        auto part = ft;
        while (types[part].kind == Kind::Array)
            part = types[part].element;
        if (types[part].kind == Kind::Record && !types[part].foreign) {
            prepare_record(part, s.span);
            if (!types[part].complete) {
                held.push_back(part);
                return;
            }
        }
    }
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

#include "front/sema/Checker.h"
#include <algorithm>

namespace huc::front {
using syntax::Decl;
namespace {
bool lifecycle(Decl::Kind k) {
    return k == Decl::Constructor || k == Decl::Drop || k == Decl::Copy;
}
On on(Decl::Kind k) {
    if (k == Decl::Constructor)
        return On::Init;
    if (k == Decl::Copy)
        return On::Copy;
    if (k == Decl::Drop)
        return On::Drop;
    return On::Function;
}
} // namespace

SymbolId Checker::register_function(DeclId key, TypeId signature, Attributes attrs, bool impl) {
    if (d.stopped())
        return {};
    auto &decl = tree.decls[key];
    auto &name = decl.name;
    SymbolId prior;
    if (owner) {
        auto &t = types[owner];
        if (decl.kind == Decl::Constructor) {
            auto &params = types[signature].signature.parameters;
            for (auto init : t.constructors)
                if (types[symbols[init].type].signature.parameters == params) {
                    prior = init;
                    break;
                }
        } else if (decl.kind == Decl::Copy)
            prior = t.copy;
        else if (decl.kind == Decl::Drop)
            prior = t.drop;
        else if (auto it = t.members.find(name.text); it != t.members.end())
            prior = it->second;
        if (impl && (!prior && (lifecycle(decl.kind) || attrs.virtual_ || attrs.override_ ||
                                attrs.abstract))) {
            d.report(D::err_impl_member, name.span, {name.text});
            return {};
        }
    } else {
        auto it = p.registry.find(space + "::" + name.text);
        if (it != p.registry.end())
            prior = it->second;
    }
    bool complete = !decl.forward || attrs.abstract || attrs.fieldwise;
    if (prior) {
        auto &s = symbols[prior];
        if (s.kind != SymbolKind::Function || s.module != module || s.definition ||
            (owner && (!impl || decl.forward))) {
            // Only an init can have the same name and another signature.
            syntax::TypeId alias;
            if (decl.kind == Decl::Constructor)
                for (size_t i = 1; i < decl.members.size() && !alias; ++i)
                    alias = target_alias(tree.decls[tree.decls[s.declaration].members[i]].type,
                                         tree.decls[decl.members[i]].type);
            auto &message = duplicate(name, prior);
            if (alias)
                message.note(D::note_target_alias, tree.types[alias].span,
                             {tree.types[alias].name.str(), types[p.type_refs[alias.index]].name});
            return {};
        }
        auto mismatch = [&](std::string part) {
            d.report(D::err_forward_mismatch, name.span, {s.name, part})
                .note(D::note_declaration, s.span, {s.name});
            return SymbolId{};
        };
        if (s.type != signature || decl.receiver != s.receiver)
            return mismatch("signature");
        if (s.published != decl.published)
            return mismatch("visibility");
        if (s.attrs.exported != attrs.exported || s.attrs.virtual_ != attrs.virtual_ ||
            s.attrs.override_ != attrs.override_ || s.attrs.kernel != attrs.kernel)
            return mismatch("attributes");
        bind(key, prior);
        if (complete) {
            s.definition = key;
            s.attrs = attrs;
        }
        return prior;
    }
    auto id = declare(key, SymbolKind::Function, signature, owner);
    auto &s = symbols[id];
    s.attrs = attrs;
    if (complete)
        s.definition = key;
    else if (!decl.deferred)
        forwards.push_back(id);
    p.functions.push_back(id);
    if (owner) {
        auto &t = types[owner];
        switch (decl.kind) {
        case Decl::Constructor:
            s.qualified += "." + std::to_string(t.constructors.size());
            t.constructors.push_back(id);
            break;
        case Decl::Copy:
            t.copy = id;
            t.advanced = true;
            break;
        case Decl::Drop:
            t.drop = id;
            t.advanced = true;
            if (attrs.virtual_) {
                if (!t.dynamic || !t.inheritable || t.drop_slot >= 0)
                    d.report(D::err_virtual_drop, name.span, {t.name});
                else {
                    t.drop_slot = t.slots.size();
                    t.slots.push_back({}); // one slot per whole-object destructor
                }
            }
            break;
        default:
            check_override(id, p.member(t.base, name.text));
            t.members.emplace(name.text, id);
        }
    }
    if (!owner && module == p.graph.root && space == p.graph.root_name && s.name == "main") {
        p.entry = id;
        auto &sig = types[signature].signature;
        if (!sig.parameters.empty() || sig.result != i32_type || attrs.calling == Convention::C ||
            attrs.kernel)
            d.report(D::err_entry_point, s.span, {space});
    }
    if (attrs.exported) {
        if (attrs.calling == Convention::Native || owner || s.name == "main")
            d.report(D::err_export, name.span,
                     {name.text, "requires a free callconv(c) function other than main"});
        if (auto [prev, ok] = exports.emplace(name.text, id); !ok)
            d.report(D::err_export, name.span, {name.text, "duplicate C link name"})
                .note(D::note_declaration, symbols[prev->second].span, {name.text});
    }
    return id;
}

void Checker::check_exports() {
    for (auto &[name, id] : exports) {
        auto &fn = symbols[id];
        if (c.keyword(name)) {
            d.report(D::err_export, fn.span, {name, "the name is a C keyword"});
            return;
        }
        for (auto &decl : c.external(name)) {
            if (!decl.function || decl.definition) {
                d.report(D::err_export, fn.span,
                         {name, "the C symbol is already defined or names an object"})
                    .note(D::note_declaration, decl.declaration, {name});
                return;
            }
            auto sig = foreign_type(decl.type);
            if (sig != fn.type || decl.no_return) {
                d.report(D::err_c_prototype, decl.declaration, {name, "signature"})
                    .note(D::note_declaration, fn.span, {name});
                return;
            }
        }
    }

    // Keep declarations distinct for lookup and navigation, but compare
    // addresses by link name, including C prototypes of HUC exports.
    auto linked = exports;
    for (auto &[key, id] : imported) {
        auto &sym = symbols[id];
        auto &name = c.decl(sym.foreign).link_name;
        if (name.empty())
            continue;
        sym.link_symbol = linked.try_emplace(name, id).first->second;
        if (symbols[sym.link_symbol].attrs.exported)
            sym.weak = false;
    }
}

void Checker::check_override(SymbolId id, SymbolId inherited) {
    auto &s = symbols[id];
    auto &t = types[owner];
    auto &a = s.attrs;
    bool new_slot = a.abstract || a.virtual_;
    if ((new_slot || a.override_) &&
        (!s.borrowed() || !t.dynamic || (new_slot && !t.inheritable))) {
        d.report(D::err_virtual_member, s.span,
                 {s.name, a.override_  ? "override"
                          : a.abstract ? "abstract"
                                       : "virtual"});
        return;
    }
    if (a.override_) {
        auto &sig = types[s.type].signature;
        if (inherited && symbols[inherited].slot >= 0) {
            auto &parent = symbols[inherited];
            auto &old = types[parent.type].signature;
            if (s.receiver == parent.receiver && sig.result == old.result &&
                sig.parameters.size() == old.parameters.size() && !sig.parameters.empty() &&
                std::equal(sig.parameters.begin() + 1, sig.parameters.end(),
                           old.parameters.begin() + 1)) {
                s.slot = parent.slot;
                t.slots.at(s.slot) = id;
                return;
            }
        }
        d.report(D::err_override, s.span, {s.name});
    } else if (inherited) {
        auto &old = symbols[inherited];
        d.report(old.slot < 0 ? D::err_inherited_name : D::err_missing_override, s.span, {s.name})
            .note(D::note_declaration, old.span, {old.name});
    } else if (new_slot) {
        if (t.slots.size() >= uint64_t{1} << 28) {
            d.report(D::err_virtual_table_limit, s.span, {s.name});
            return;
        }
        s.slot = t.slots.size();
        t.slots.push_back(id);
    }
}

void Checker::add_function(DeclId key, bool in_impl, SymbolId activation) {
    auto &decl = tree.decls[key];
    auto a = attributes(decl.attributes, on(decl.kind));
    if (a.fieldwise && (!decl.forward || in_impl)) {
        d.report(D::err_fieldwise_form, decl.name.span, {decl.name.text});
        return;
    }
    if (in_impl && (types[owner].kind == Kind::Enum || decl.forward) &&
        (lifecycle(decl.kind) || a.virtual_ || a.abstract || a.override_)) {
        d.report(D::err_impl_member, decl.name.span, {decl.name.text});
        return;
    }
    bool forward = decl.forward && !decl.deferred && !a.abstract && !a.fieldwise;
    if (a.abstract && !decl.forward)
        d.report(D::err_abstract_body, decl.name.span, {decl.name.text});
    if (forward)
        for (auto &attr : decl.attributes) {
            auto &n = attr.name.text;
            if (n != "virtual" && n != "override" && n != "callconv" && n != "export")
                d.report(D::err_forward_attribute, attr.span, {n});
        }
    if (a.kernel)
        d.report(D::err_unsupported, decl.name.span, {"GPU kernel", req.target.triple});
    if (a.calling == Convention::C && owner)
        d.report(D::err_c_convention, decl.name.span, {decl.name.text});
    Signature sig{decl.kind == Decl::Constructor ? void_type : type(decl.type), {}, a.calling};
    for (auto param : decl.members) {
        auto &v = tree.decls[param];
        if (v.receiver != Receiver::None) {
            if (v.receiver == Receiver::Borrow || v.receiver == Receiver::MutBorrow)
                sig.parameters.push_back(types.pointer(owner, v.mut));
            else
                sig.parameters.push_back(owner);
        } else
            sig.parameters.push_back(type(v.type));
    }
    if (decl.kind == Decl::Constructor && decl.receiver != Receiver::MutBorrow)
        d.report(D::err_init_signature, decl.name.span);
    if (decl.kind == Decl::Drop && (decl.receiver != Receiver::MutBorrow ||
                                    sig.parameters.size() != 1 || sig.result != void_type))
        d.report(D::err_drop_signature, decl.name.span);
    if (decl.kind == Decl::Copy) {
        if (decl.receiver != Receiver::Borrow || sig.parameters.size() != 1 || sig.result != owner)
            d.report(D::err_copy_signature, decl.name.span, {types[owner].name});
        if (symbols[types[owner].declaration].attrs.nocopy)
            d.report(D::err_nocopy_method, decl.name.span, {types[owner].name});
    }
    auto sig_id = types.function(sig);
    validate_signature(sig_id, decl.span);
    SymbolId id;
    if (activation && !d.stopped()) {
        auto fn = symbols[activation];
        if (fn.type != sig_id || decl.receiver != fn.receiver) {
            d.report(D::err_forward_mismatch, decl.name.span, {fn.name, "compiler signature"})
                .note(D::note_declaration, fn.span, {fn.name});
            return;
        }
        fn.declaration = fn.definition = key;
        fn.span = decl.name.span;
        fn.attrs = a;
        fn.params.clear();
        fn.initializers.clear();
        id = symbols.add(std::move(fn));
        bind(key, id);
    } else
        id = register_function(key, sig_id, a, in_impl);
    if (!id)
        return;
    auto &f = symbols[id];
    function = id;
    f.params.clear();
    for (size_t i = 0; i < decl.members.size(); ++i) {
        auto param = decl.members[i];
        auto &v = tree.decls[param];
        auto ty = v.receiver != Receiver::None ? owner : sig.parameters[i];
        auto sym = declare(param, SymbolKind::Parameter, ty);
        auto &s = symbols[sym];
        s.attrs = attributes(v.attributes, On::Parameter);
        if (forward && !v.attributes.empty())
            d.report(D::err_forward_attribute, v.span, {v.attributes.front().name.text});
        if (s.attrs.noalias && !types[ty].pointer())
            d.report(D::err_attribute_target, s.span, {"noalias", "a non-pointer parameter"});
        f.params.push_back(sym);
    }
    function = {};
    if (!owner || in_impl) {
        auto preceding = owner ? types[owner].fields.size() : 0;
        auto original = activation ? symbols[activation].declaration : f.declaration;
        if (owner && decl.kind == Decl::Constructor && tree.decls[original].defined_in_record) {
            // Delaying the body does not make later fields legal targets
            // of entries in an inline constructor.
            auto &fields = types[owner].fields;
            auto where = tree.decls[original].name.span;
            preceding = std::count_if(fields.begin(), fields.end(), [&](auto field) {
                return symbols[field].span.begin < where.begin;
            });
        }
        check_function(key, preceding);
    }
}

void Checker::check_function(DeclId key, size_t preceding_fields) {
    auto id = p.binding(key);
    if (!id)
        return;
    poll(req.cancellation);
    auto &fn = symbols[id];
    auto &decl = tree.decls[key];
    function = id;
    scopes.emplace_back();
    for (auto param : fn.params) {
        local(param);
        auto &s = symbols[param];
        if (decl.body && !s.borrowed() && types[s.type].aggregate())
            require_object(s.type, s.span, "parameter");
    }
    auto result = types[fn.type].signature.result;
    if (decl.body && result != void_type && result != never_type)
        require_object(result, decl.name.span, "function result");
    if (decl.kind == Decl::Constructor && (decl.body || fn.attrs.fieldwise))
        check_init(id, preceding_fields);
    if (decl.body)
        statement(decl.body, false);
    scopes.pop_back();
    function = {};
}

void Checker::check_init(SymbolId id, size_t preceding_fields) {
    auto &fn = symbols[id];
    auto &decl = p.definition(id);
    auto &rec = types[owner];
    auto next = rec.fields.begin();
    const auto end = next + static_cast<ptrdiff_t>(preceding_fields);
    auto field = [&](const std::string &name) -> SymbolId {
        auto it = rec.members.find(name);
        if (it == rec.members.end())
            return {};
        auto pos = std::find(next, end, it->second);
        if (pos == end)
            return {};
        next = pos + 1;
        return *pos;
    };
    if (fn.attrs.fieldwise) {
        for (size_t j = 1; j < fn.params.size(); ++j) {
            auto param = fn.params[j];
            auto &s = symbols[param];
            if (s.mut)
                d.report(D::err_fieldwise_mut, s.span, {s.name});
            auto member = field(s.name);
            if (!member) {
                d.report(D::err_fieldwise_parameter, s.span, {s.name});
                return;
            }
            auto target = symbols[member].type;
            if (types.rank(s.type, target) < 0)
                d.report(D::err_fieldwise_type, s.span,
                         {s.name, types[s.type].name, types[target].name})
                    .note(D::note_declaration, symbols[member].span, {s.name});
            fn.initializers.push_back({member, {}, param});
        }
    } else {
        for (auto &entry : decl.initializers) {
            if (d.stopped())
                return;
            if (!entry.field) {
                if (!rec.base) {
                    d.report(D::err_base_entry, entry.span, {rec.name});
                    return;
                }
                base_entry = entry.value;
                transfer(entry.value, rec.base, true);
                base_entry = {};
                fn.initializers.push_back({{}, entry.value});
            } else {
                auto member = field(entry.field.text);
                if (!member) {
                    d.report(D::err_init_entry, entry.span,
                             {entry.field.text, "unknown, repeated, or out of order"});
                    return;
                }
                refer(entry.field.span, member);
                transfer(entry.value, symbols[member].type);
                fn.initializers.push_back({member, entry.value});
            }
        }
    }
    if (!d.stopped())
        finish_init(id);
}

// Fill all omitted entries only after type completion. A field declared
// below an inline initializer can be defaulted, but never named by it.
void Checker::finish_init(SymbolId id) {
    auto &fn = symbols[id];
    auto &record = types[fn.owner];
    auto written = std::move(fn.initializers);
    fn.initializers.clear();
    auto next = written.begin();
    if (record.base) {
        if (next != written.end() && !next->field)
            fn.initializers.push_back(*next++);
        else {
            check_default(record.base, fn.span, true);
            fn.initializers.push_back({});
        }
    }
    for (auto field : record.fields) {
        auto &s = symbols[field];
        if (s.name == "_")
            continue;
        if (next != written.end() && field == next->field) {
            // A fieldwise argument can be built separately at its natural
            // alignment. An explicit entry must construct in the field.
            if (s.under_aligned && !next->parameter && runs_init(s.type, next->value))
                d.report(D::err_packed_field, where(next->value), {"construct in", s.name})
                    .note(D::note_declaration, s.span, {s.name});
            fn.initializers.push_back(*next++);
            continue;
        }
        auto &decl = tree.decls[s.declaration];
        if (s.attrs.noinit)
            continue;
        if (s.under_aligned && runs_init(s.type, decl.value))
            d.report(D::err_packed_field, fn.span, {"construct in", s.name})
                .note(D::note_declaration, s.span, {s.name});
        if (!decl.value) {
            if (!s.mut)
                d.report(D::err_field_initializer, fn.span, {record.name, s.name})
                    .note(D::note_declaration, s.span, {s.name});
            else
                check_default(s.type, s.span);
        }
        fn.initializers.push_back({field, decl.value});
    }
}
} // namespace huc::front

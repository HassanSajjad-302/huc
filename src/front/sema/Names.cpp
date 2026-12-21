#include "front/sema/Checker.h"
#include <algorithm>

namespace huc::front {
using syntax::Decl;
using syntax::Path;

bool Checker::intrinsic_name(std::string_view name) const {
    return name == "bit_as" || name == "offset_of" || name == "enum_as" || name == "init_at" ||
           name == "drop_at" || name == "volatile_load" || name == "volatile_store" ||
           name == "source_file" || name == "source_line" || name == "staged_file" ||
           name == "staged_line";
}

void Checker::bind(DeclId decl, SymbolId id) {
    p.bindings.at(decl.index) = id;
    auto span = tree.decls[decl].name.span;
    p.references.push_back({span, id, true});
    auto &type = types[symbols[id].type];
    if (type.foreign && !c.complete(type.foreign, boundary))
        p.incomplete_c_uses.insert(span);
}
void Checker::refer(Span where, SymbolId id) {
    if (id)
        p.references.push_back({where, id, false});
}
void Checker::duplicate(syntax::Name name, SymbolId prev) {
    d.report(D::err_duplicate_name, name.span, {name.text})
        .note(D::note_declaration, symbols[prev].span, {name.text});
}
SymbolId Checker::declare(DeclId id, SymbolKind kind, TypeId type, TypeId container) {
    auto &decl = tree.decls[id];
    auto &n = decl.name;
    if (n.text == "_" && kind != SymbolKind::Field)
        d.report(D::err_reserved_name, n.span, {"_", "a declaration"});
    if (intrinsic_name(n.text) && !container)
        d.report(D::err_intrinsic_name, n.span, {n.text, "a declaration"});
    std::string prefix = space;
    if (container)
        prefix = symbols[types[container].declaration].qualified;
    else if (function)
        prefix = symbols[function].qualified;
    auto result = symbols.add({kind, n.text, prefix + "::" + n.text, n.span, type, module, id,
                               decl.forward ? DeclId{} : id, container});
    auto &symbol = symbols[result];
    symbol.mut = decl.mut;
    symbol.published = decl.published;
    symbol.receiver = decl.receiver;
    bind(id, result);
    if (!(container || function || symbol.tracked())) {
        auto [prev, ok] = p.registry.try_emplace(symbol.qualified, result);
        if (!ok)
            duplicate(n, prev->second);
        if (auto it = p.graph.modules[module].aliases.find(n.text);
            it != p.graph.modules[module].aliases.end())
            d.report(D::err_import_alias, n.span, {n.text, it->second});
    }
    return result;
}
void Checker::local(SymbolId id) {
    auto &s = symbols[id];
    auto [it, ok] = scopes.back().locals.try_emplace(s.name, id);
    if (!ok)
        duplicate({s.name, s.span}, it->second);
}
SymbolId Checker::result_local() const {
    for (auto i = scopes.rbegin(); i != scopes.rend(); ++i)
        if (i->result)
            return i->result;
    return {};
}

SymbolId Checker::lookup(const Path &path, bool report, TypeId *qualifier) {
    auto &parts = path.parts;
    auto &last = parts.back();
    if (parts.size() == 1) {
        for (auto i = scopes.rbegin(); i != scopes.rend(); ++i) {
            if (auto found = i->locals.find(last.text); found != i->locals.end()) {
                refer(last.span, found->second);
                return found->second;
            }
        }
    } else if (parts.size() == 2 && parts[0].text == "c")
        return foreign_name(last, report);
    auto &m = p.graph.modules[module];
    auto visible = [&](SymbolId sym, Span site) {
        auto &s = symbols[sym];
        if (s.module != module && !s.published) {
            if (report)
                d.report(D::err_private_name, site, {s.name, p.graph.modules[s.module].name})
                    .note(D::note_declaration, s.span, {s.name});
            return false;
        }
        refer(site, sym);
        return true;
    };
    // A qualified path can end with Type::method. The same file retains
    // access to its private declarations across reopened namespace sections.
    auto find = [&](size_t length, bool as_type) -> SymbolId {
        std::string ns = space;
        if (length > 1) {
            ns = parts[0].text;
            if (auto alias = m.aliases.find(ns); alias != m.aliases.end())
                ns = alias->second;
            for (size_t i = 1; i + 1 < length; ++i)
                ns += "." + parts[i].text;
            if (!m.visible.contains(ns) &&
                !(module == p.graph.root &&
                  p.registry.contains(ns + "::" + parts[length - 1].text) &&
                  symbols[p.registry.at(ns + "::" + parts[length - 1].text)].module == module))
                return {};
        }
        auto it = p.registry.find(ns + "::" + parts[length - 1].text);
        if (it == p.registry.end() || (as_type && !symbols[it->second].is_type()))
            return {};
        return it->second;
    };
    if (parts.size() >= 2) {
        if (auto type_sym = find(parts.size() - 1, true)) {
            if (!visible(type_sym, parts[parts.size() - 2].span))
                return {};
            auto type = symbols[type_sym].type;
            if (qualifier)
                *qualifier = type;
            auto sym = p.member(type, last.text);
            if (!sym && report)
                d.report(D::err_unknown_member, last.span, {types[type].name, last.text});
            refer(last.span, sym);
            return sym;
        }
    }
    if (auto sym = find(parts.size(), false))
        return visible(sym, last.span) ? sym : SymbolId{};
    if (report) {
        if (parts.size() > 1) {
            auto qual = path.str(".");
            qual.resize(qual.size() - 1 - last.text.size());
            if (!m.visible.contains(qual) && !m.aliases.contains(parts[0].text)) {
                d.report(D::err_module_hidden, path.span(), {qual});
                return {};
            }
        }
        d.report(D::err_unknown_name, path.span(), {path.str()});
    }
    return {};
}

// Looking at a name to rank overloads must not resolve it again after
// another C block, an impl or a namespace switch changes the lookup view.
Checker::NameBinding Checker::resolve_name(ExprId id) {
    auto [it, added] = resolved_names.try_emplace(id);
    auto &result = it->second;
    if (added)
        result.symbol = lookup(tree.exprs[id].path, true, &result.qualifier);
    return result;
}

TypeId Checker::type(syntax::TypeId id) {
    if (!id)
        return error_type;
    auto &binding = p.type_refs.at(id.index);
    if (binding)
        return binding;
    auto &s = tree.types[id];
    binding = error_type;
    switch (s.kind) {
    case syntax::Type::Named: {
        if (s.name.parts.size() == 1)
            if (auto primitive = types.named(s.name.parts[0].text))
                return binding = primitive;
        auto sym = lookup(s.name);
        if (!sym)
            break;
        if (!symbols[sym].is_type()) {
            d.report(D::err_object_type, s.span, {s.name.str(), "a type"});
            break;
        }
        binding = symbols[sym].type;
        if (auto record = types[binding].foreign; record && !c.complete(record, boundary))
            p.incomplete_c_uses.insert(s.span);
        break;
    }
    case syntax::Type::Pointer: {
        auto elem = type(s.element);
        if (elem == void_type || elem == never_type) {
            d.report(D::err_object_type, s.span, {types[elem].name, "a pointee"});
            break;
        }
        binding = types.pointer(elem, s.writable);
        break;
    }
    case syntax::Type::Array: {
        auto elem = type(s.element);
        auto n = syntax::parse_number(s.count.text);
        if (!n.valid)
            break;
        Integer size(n.digits, n.base);
        if (!n.suffix.empty()) {
            auto kind = types.named(n.suffix);
            if (kind && !size.fits(types[kind].size * 8, types[kind].is_signed)) {
                d.report(D::err_literal_range, s.count.span, {size.str(), types[kind].name});
                break;
            }
        }
        if (!size.fits(63, false) || size.is_zero()) {
            d.report(D::err_array_count, s.count.span, {s.count.text});
            break;
        }
        binding = types.array(elem, size.low_bits());
        require_object(elem, s.span, "array element");
        layout(binding, s.span, false);
        break;
    }
    case syntax::Type::Function: {
        auto a = attributes(s.attributes, On::FunctionType);
        Signature sig{type(s.element), {}, a.calling};
        for (auto arg : s.params)
            sig.parameters.push_back(type(arg));
        binding = types.function(std::move(sig));
        validate_signature(binding, s.span);
        // Function types may mention opaque structures. If a complete
        // declaration is available, an abstract object still cannot
        // cross this boundary by value.
        auto check = [this, span = s.span](TypeId t) {
            if (types[t].abstract)
                d.report(D::err_abstract_value, span, {types[t].name});
        };
        auto validate = [this, check](TypeId t) {
            if (types[t].kind != Kind::Record)
                return;
            if (types[t].complete)
                check(t);
            else
                pending.push_back([check, t] { check(t); });
        };
        auto &signature = types[binding].signature;
        validate(signature.result);
        for (auto t : signature.parameters)
            validate(t);
        break;
    }
    case syntax::Type::Error:
        break;
    }
    return binding;
}

bool Checker::c_signature(TypeId id, bool nested) const {
    auto &t = types[id];
    if (t.kind == Kind::Invalid)
        return true;
    if (t.kind == Kind::Enum)
        return false;
    if (t.aggregate()) {
        if (!nested)
            return false;
        if (t.kind == Kind::Array)
            return c_signature(t.element, true);
        return bool(t.foreign);
    }
    if (t.pointer())
        return c_signature(t.element, true);
    if (t.callable()) {
        if (t.signature.calling != Convention::C || t.signature.variadic ||
            !c_signature(t.signature.result))
            return false;
        for (auto param : t.signature.parameters)
            if (!c_signature(param))
                return false;
    }
    return id != never_type;
}

void Checker::validate_signature(TypeId id, Span site) {
    auto &t = types[id];
    auto &sig = t.signature;
    if (sig.calling == Convention::Slot) {
        if (sig.parameters.empty() || !types[sig.parameters.front()].pointer() ||
            !types[types[sig.parameters.front()].element].dynamic)
            d.report(D::err_function_type, site,
                     {t.name, "a virtual slot needs a pointer to a virtual structure first"});
    }
    if (sig.calling == Convention::C && !c_signature(sig.result))
        d.report(D::err_c_signature, site, {types[sig.result].name, "result"});
    for (auto param : sig.parameters) {
        if (param == void_type || param == never_type)
            d.report(D::err_object_type, site, {types[param].name, "a parameter"});
        if (sig.calling == Convention::C && !c_signature(param))
            d.report(D::err_c_signature, site, {types[param].name, "parameter"});
    }
}

SymbolId Checker::foreign_name(const syntax::Name &n, bool report) {
    auto id = c.lookup(boundary, n.text, n.span, report);
    if (!id)
        return {};
    auto &fact = c.decl(id);
    auto key = std::tuple(fact.unit, n.text, fact.type);
    auto [entry, added] = imported.try_emplace(key);
    if (added) {
        auto type = foreign_type(fact.type);
        if (fact.kind == foreign::Entity::Function && fact.no_return && types[type].callable()) {
            auto sig = types[type].signature;
            sig.result = never_type;
            type = types.function(std::move(sig));
            types[type].foreign = fact.type;
        }
        auto kind = SymbolKind::Alias;
        switch (fact.kind) {
        case foreign::Entity::Function:
            kind = SymbolKind::Function;
            break;
        case foreign::Entity::Constant:
            kind = SymbolKind::Constant;
            break;
        case foreign::Entity::Global:
            kind = SymbolKind::Global;
            break;
        case foreign::Entity::Type:
            break;
        }
        auto sym = symbols.add({kind, n.text, "c::" + n.text, fact.span, type, module});
        auto &s = symbols[sym];
        s.foreign = id;
        s.mut = !fact.fixed;
        s.volatile_ = fact.is_volatile;
        s.thread_local_storage = fact.thread_local_storage;
        s.value = fact.constant;
        s.alignment = types[type].align;
        if (type == error_type && report)
            d.report(D::err_c_type, n.span, {c.type(fact.type).spelling, n.text});
        entry->second = sym;
    }
    refer(n.span, entry->second);
    return entry->second;
}
TypeId Checker::foreign_type(foreign::TypeId id) {
    if (!id)
        return error_type;
    auto [it, added] = p.foreign_types.try_emplace(id, error_type);
    if (!added)
        return it->second;
    auto &mapped = it->second;
    auto &ct = c.type(id);
    using FK = foreign::Kind;
    switch (ct.kind) {
    case FK::Void:
        mapped = void_type;
        break;
    case FK::Char:
        mapped = char_type;
        break;
    case FK::Bool:
        mapped = bool_type;
        break;
    case FK::Float:
        if (ct.size == 4 || ct.size == 8)
            mapped = builtin(ct.size == 4 ? Builtin::F32 : Builtin::F64);
        break;
    case FK::Signed:
    case FK::Unsigned:
        if (ct.pointer_sized && ct.size == 8)
            mapped = ct.kind == FK::Signed ? builtin(Builtin::ISize) : usize_type;
        else
            mapped = types.integer(ct.size, ct.kind == FK::Signed);
        break;
    case FK::Pointer: {
        auto elem = foreign_type(ct.element);
        if (elem == void_type)
            elem = builtin(Builtin::U8);
        if (elem != error_type)
            mapped = types[elem].callable() ? elem : types.pointer(elem, !ct.read_only);
        break;
    }
    case FK::Array: {
        auto elem = foreign_type(ct.element);
        if (elem == error_type || (ct.count && !ct.size))
            break;
        mapped = types.array(elem, ct.count);
        auto &t = types[mapped];
        t.complete = ct.count != 0;
        t.size = ct.size;
        t.align = ct.align;
        t.representation = id;
        break;
    }
    case FK::Record: {
        if (auto previous = c_records.find(ct.identity); previous != c_records.end())
            return mapped = previous->second;
        mapped = types.record("c::" + ct.spelling, {});
        c_records[ct.identity] = mapped;
        auto &t = types[mapped];
        t.foreign = t.representation = id;
        t.is_union = ct.is_union;
        t.foreign_declaration = ct.declaration;
        t.sealed = ct.defined_record();
        t.complete = ct.size != 0;
        t.size = ct.size;
        t.align = ct.align;
        for (auto &f : ct.fields) {
            auto elem = foreign_type(f.type);
            if (f.width && elem == char_type)
                elem = types.integer(1, types[char_type].is_signed);
            if (f.anonymous && types[elem].kind == Kind::Record) {
                // C exposes anonymous record members in the enclosing
                // scope, including their accumulated byte/bit offsets.
                for (auto nested : types[elem].fields) {
                    auto copy = symbols[nested];
                    copy.owner = mapped;
                    copy.qualified = t.name + "." + copy.name;
                    copy.bit_offset += f.bit_offset;
                    copy.mut &= !f.fixed;
                    copy.volatile_ |= f.is_volatile;
                    copy.alignment = std::min(copy.alignment, t.align);
                    while (copy.alignment > 1 && (copy.bit_offset / 8) % copy.alignment)
                        copy.alignment /= 2;
                    copy.under_aligned = copy.alignment < types[copy.type].align;
                    auto sym = symbols.add(std::move(copy));
                    t.fields.push_back(sym);
                    if (!symbols[sym].name.empty())
                        t.members[symbols[sym].name] = sym;
                }
                continue;
            }
            auto sym = symbols.add(
                {SymbolKind::Field, f.name, t.name + "." + f.name, f.declaration, elem, module});
            auto &s = symbols[sym];
            s.owner = mapped;
            if (s.span)
                p.references.push_back({s.span, sym, true});
            s.mut = !f.fixed;
            s.volatile_ = f.is_volatile;
            s.bit_offset = f.bit_offset;
            s.attrs.bits = f.width;
            s.alignment = std::min(t.align, types[elem].align);
            while (s.alignment > 1 && (f.bit_offset / 8) % s.alignment)
                s.alignment /= 2;
            s.under_aligned = s.alignment < types[elem].align;
            t.fields.push_back(sym);
            if (!f.name.empty())
                t.members[f.name] = sym;
        }
        break;
    }
    case FK::Function: {
        Signature sig{
            ct.no_return ? never_type : foreign_type(ct.element), {}, Convention::C, ct.variadic};
        for (auto arg : ct.params)
            sig.parameters.push_back(foreign_type(arg));
        if (sig.result == error_type || std::find(sig.parameters.begin(), sig.parameters.end(),
                                                  error_type) != sig.parameters.end())
            break;
        mapped = types.function(std::move(sig));
        if (!types[mapped].foreign)
            types[mapped].foreign = id;
        break;
    }
    case FK::Invalid:
        break;
    }
    return mapped;
}
} // namespace huc::front

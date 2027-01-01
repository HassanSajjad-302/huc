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

void Checker::record_type_use(Span span, TypeId id) {
    auto &t = types[id];
    if (t.kind == Kind::Record && (!t.complete || (t.foreign && !complete_here(id, span))))
        p.incomplete_uses.insert(span);
}
void Checker::bind(DeclId decl, SymbolId id) {
    if (d.stopped())
        return; // Tools see only what was checked before the error.
    p.bindings.at(decl.index) = id;
    auto span = tree.decls[decl].name.span;
    p.references.push_back({span, id, true});
    // A type's defining name describes the resulting type. Other declarations,
    // including parameters of forwards, have only the layout visible here.
    if (symbols[id].kind != SymbolKind::Type)
        record_type_use(span, symbols[id].type);
}
void Checker::refer(Span where, SymbolId id) {
    if (id)
        p.references.push_back({where, id, false});
}
Diagnostic &Checker::duplicate(syntax::Name name, SymbolId prev) {
    return d.report(D::err_duplicate_name, name.span, {name.text})
        .note(D::note_declaration, symbols[prev].span, {name.text});
}

// Two ways to write one type. Find the `usize` or `isize` without which they
// would be two types, if there is one.
syntax::TypeId Checker::target_alias(syntax::TypeId a, syntax::TypeId b) const {
    if (auto target = alias_targets[a.index])
        a = target;
    if (auto target = alias_targets[b.index])
        b = target;
    if (a == b)
        return {};
    auto &x = tree.types[a], &y = tree.types[b];
    if (x.kind != y.kind)
        return {};
    if (x.kind == syntax::Type::Named) {
        auto first = x.name.str(), second = y.name.str();
        if (first == second)
            return {};
        if (first == "usize" || first == "isize")
            return a;
        return second == "usize" || second == "isize" ? b : syntax::TypeId{};
    }
    syntax::TypeId found;
    if (x.element)
        found = target_alias(x.element, y.element);
    for (size_t i = 0; i < x.params.size() && !found; ++i)
        found = target_alias(x.params[i], y.params[i]);
    return found;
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

SymbolId Checker::lookup(const Path &path, TypeId *qualifier) {
    if (d.stopped())
        return {};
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
        return foreign_name(last);
    auto &m = p.graph.modules[module];
    auto visible = [&](SymbolId sym, Span site) {
        auto &s = symbols[sym];
        if (s.module != module && !s.published) {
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
            record_type_use(parts[parts.size() - 2].span, type);
            if (qualifier)
                *qualifier = type;
            prepare_record(type, path.span());
            auto sym = p.member(type, last.text);
            if (!sym && (types[type].kind != Kind::Record ||
                         require_object(type, path.span(), "member access", true)))
                d.report(D::err_unknown_member, last.span, {types[type].name, last.text})
                    .note(D::note_declaration, symbols[type_sym].span, {types[type].name});
            refer(last.span, sym);
            return sym;
        }
    }
    if (auto sym = find(parts.size(), false))
        return visible(sym, last.span) ? sym : SymbolId{};
    if (parts.size() > 1) {
        auto qual = path.str(".");
        qual.resize(qual.size() - 1 - last.text.size());
        if (!m.visible.contains(qual) && !m.aliases.contains(parts[0].text)) {
            d.report(D::err_module_hidden, path.span(), {qual});
            return {};
        }
    }
    d.report(D::err_unknown_name, path.span(), {path.str()});
    return {};
}

// Reuse the binding from overload ranking and record each reference once.
Checker::NameBinding Checker::resolve_name(ExprId id) {
    auto [it, added] = resolved_names.try_emplace(id);
    auto &result = it->second;
    if (added)
        result.symbol = lookup(tree.exprs[id].path, &result.qualifier);
    return result;
}

TypeId Checker::type(syntax::TypeId id, std::string_view inline_field) {
    if (d.stopped())
        return error_type;
    auto &binding = p.type_refs.at(id.index);
    if (binding)
        return binding;
    auto &s = tree.types[id];
    binding = error_type;
    if (s.inferred) {
        if (!inline_field.empty())
            d.report(D::err_auto_field, s.span, {std::string(inline_field)});
        else
            d.report(D::err_auto_context, s.span);
        return binding;
    }
    if (s.queried) {
        if (!function) {
            d.report(D::err_type_of_context, s.span, {"a declaration header"});
            return binding;
        }
        auto t = expression(s.queried);
        if (t == null_type)
            d.report(D::err_type_of_operand, s.span, {text(s.queried)});
        else if (!d.stopped())
            binding = t;
        return binding;
    }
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
        if (!inline_field.empty() && symbols[sym].type == owner) {
            d.report(D::err_recursive_layout, s.span,
                     {types[owner].name, std::string(inline_field)});
            break;
        }
        binding = symbols[sym].type;
        if (s.name.parts.size() == 2 && s.name.parts.front().text == "c")
            direct_c_types.emplace(s.span, binding);
        if (symbols[sym].kind == SymbolKind::Alias && symbols[sym].declaration) {
            if (s.name.parts.size() > 1 && symbols[sym].module == module)
                use_alias(sym, binding);
            // Save the final spelling now. Looking up an imported alias again
            // during a diagnostic would use the caller's namespace.
            auto target = tree.decls[symbols[sym].declaration].type;
            alias_targets[id.index] =
                alias_targets[target.index] ? alias_targets[target.index] : target;
        }
        record_type_use(s.span, binding);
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
        auto elem = type(s.element, inline_field);
        auto n = syntax::parse_number(s.count.text);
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
        // An array field can be named before its element has a layout.
        // Its count is already fixed. Complete the dimensions inside-out
        // when the enclosing record resumes.
        if (allow_wait && !inline_field.empty() && !types[elem].complete && !types[elem].foreign &&
            (types[elem].kind == Kind::Record || types[elem].kind == Kind::Array))
            binding = types.array(elem, size.low_bits());
        else
            binding = array_type(elem, size.low_bits(), s.span);
        break;
    }
    case syntax::Type::Function: {
        auto a = attributes(s.attributes, On::FunctionType);
        Signature sig{type(s.element), {}, a.calling};
        for (auto arg : s.params)
            sig.parameters.push_back(type(arg));
        binding = types.function(std::move(sig));
        validate_signature(binding, s.span);
        break;
    }
    case syntax::Type::Error:
        break;
    }
    if (d.stopped())
        binding = error_type; // An error inside leaves no type.
    return binding;
}

bool Checker::c_signature(TypeId id, bool nested) const {
    auto &t = types[id];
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
        // The name of the structure is enough. A call needs its definition.
        auto first = sig.parameters.empty() ? TypeId{} : sig.parameters.front();
        auto &object = types[types[first].element];
        if (!types[first].pointer() || object.kind != Kind::Record || object.foreign ||
            object.is_union)
            d.report(D::err_function_type, site,
                     {t.name, "a virtual slot needs a pointer to a HUC structure first"});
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

SymbolId Checker::foreign_name(const syntax::Name &n) {
    auto id = c.lookup(boundary, n.text, n.span);
    if (!id)
        return {};
    auto &fact = c.decl(id);
    if (fact.weak && fact.thread_local_storage) {
        d.report(D::err_unsupported, n.span, {"optional C thread-local address", req.target.triple})
            .explain("an absent thread-local object has no reliable null address")
            .note(D::note_source, fact.span);
        return {};
    }
    // A later C declaration can change the alignment without changing the type.
    ImportKey key{fact.unit, n.text, fact.type, fact.alignment};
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
        s.weak = fact.weak;
        s.foreign_alias = fact.alias;
        s.constant = kind == SymbolKind::Constant;
        s.value = fact.constant;
        s.alignment = kind == SymbolKind::Global ? fact.alignment : types[type].align;
        s.under_aligned = s.alignment < types[type].align;
        entry->second = sym;
        if (type == error_type) {
            refer(n.span, sym); // Tools can still go to the C declaration.
            d.report(D::err_c_type, n.span, {c.type(fact.type).spelling, n.text});
            return {};
        }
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
        t.open = !ct.count;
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
        t.complete = ct.size != 0;
        t.size = ct.size;
        t.align = ct.align;
        for (auto &f : ct.fields) {
            auto elem = foreign_type(f.type);
            // A union can end in any member. In a structure only the
            // last field can extend beyond the declared layout.
            const bool tail = ct.is_union || &f == &ct.fields.back();
            t.open |= tail && types[elem].open;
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
                    if (types[symbols[nested].type].open) {
                        auto limit = p.fixed_member_sizes.find(nested);
                        if (limit != p.fixed_member_sizes.end())
                            p.fixed_member_sizes.emplace(sym, limit->second);
                        else if (!tail)
                            p.fixed_member_sizes.emplace(sym, types[elem].size -
                                                                  symbols[nested].bit_offset / 8);
                    }
                    t.fields.push_back(sym);
                    if (!symbols[sym].name.empty())
                        t.members[symbols[sym].name] = sym;
                }
                continue;
            }
            auto sym = symbols.add(
                {SymbolKind::Field, f.name, t.name + "." + f.name, f.declaration, elem, module});
            if (!tail && types[elem].open)
                p.fixed_member_sizes.emplace(sym, types[elem].size);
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

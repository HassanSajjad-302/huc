#include "front/sema/Checker.h"
#include <algorithm>
#include <limits>

namespace huc::front {
namespace {
constexpr uint64_t object_limit = INT64_MAX / 8;
}

foreign::TypeId Checker::representation(TypeId id) {
    auto &t = types[id];
    if (t.representation)
        return t.representation;
    using FK = foreign::Kind;
    switch (t.kind) {
    case Kind::Enum:
        return t.representation = representation(t.element);
    case Kind::Integer:
        return t.representation = c.scalar(id == char_type ? FK::Char
                                           : t.is_signed   ? FK::Signed
                                                           : FK::Unsigned,
                                           t.size);
    case Kind::Bool:
        return t.representation = c.scalar(FK::Bool, 1);
    case Kind::Float:
        return t.representation = c.scalar(FK::Float, t.size);
    case Kind::Void:
    case Kind::Never:
        return t.representation = c.scalar(FK::Void, 0);
    case Kind::Pointer:
    case Kind::Function:
        return t.representation = t.slot() ? c.scalar(FK::Unsigned, 4) : c.scalar(FK::Pointer, 8);
    case Kind::Array:
        if (auto elem = representation(t.element); elem && t.complete)
            return t.representation = c.array(elem, t.count);
        break;
    default:
        break;
    }
    return {};
}

void Checker::resolve_offset(ExprId id, TypeId target) {
    auto &e = tree.exprs[id];
    uint64_t bytes = 0;
    SymbolId previous;
    for (auto &part : e.path.parts) {
        auto &record = types[target];
        auto invalid = [&](SymbolId declaration, std::string reason) {
            auto &msg = d.report(D::err_offset_field, part.span, {part.text, record.name, reason});
            if (declaration && symbols[declaration].span)
                msg.note(D::note_declaration, symbols[declaration].span,
                         {symbols[declaration].name});
        };
        if (record.kind != Kind::Record) {
            invalid(previous, "the previous field is not an inline record");
            return;
        }
        if (!require_object(target, record.foreign ? part.span : e.span, "offset_of", true))
            return;
        auto member = p.member(target, part.text);
        if (!member) {
            d.report(D::err_unknown_member, part.span, {record.name, part.text});
            return;
        }
        refer(part.span, member);
        auto &s = symbols[member];
        if (s.kind != SymbolKind::Field || s.attrs.bits || s.type == error_type) {
            invalid(member, s.attrs.bits           ? "a bit-field has no byte offset"
                            : s.type == error_type ? "unsupported field type"
                                                   : "expected a field");
            return;
        }
        bytes += s.bit_offset / 8;
        previous = member;
        target = s.type;
    }
    p.expr(id).bits = bytes;
    p.expr(id).constant = true;
}

void Checker::use_alias(SymbolId alias, TypeId id) {
    auto origin = alias_sections.find(alias);
    if (origin == alias_sections.end() || origin->second == boundary.unit)
        return;
    std::vector<TypeId> work{id};
    while (!work.empty()) {
        auto type = work.back();
        work.pop_back();
        auto &t = types[type];
        if (t.pointer() || t.kind == Kind::Array)
            work.push_back(t.element);
        else if (t.kind == Kind::Record && t.foreign) {
            auto &from = supplied_layouts[{boundary.unit, type}];
            if (!from.insert(origin->second).second)
                continue;
            for (auto field : t.fields)
                work.push_back(symbols[field].type);
        }
    }
}

bool Checker::complete_here(TypeId type, Span use) const {
    auto id = types[type].foreign;
    if (c.complete(id, boundary))
        return true;
    // A written c:: name retains its own C context. A qualified HUC
    // alias can carry only layout, even through fields and later aliases.
    auto it = direct_c_types.lower_bound(Span{use.file, use.begin, use.begin});
    for (; it != direct_c_types.end() && it->first.file == use.file && it->first.begin < use.end;
         ++it)
        if (it->second == type)
            return false;
    std::vector<foreign::UnitId> work{boundary.unit};
    std::set<foreign::UnitId> seen;
    while (!work.empty()) {
        auto unit = work.back();
        work.pop_back();
        if (!seen.insert(unit).second)
            continue;
        auto view = section_positions.find(unit);
        if (view != section_positions.end() && c.complete(id, view->second))
            return true;
        if (auto next = supplied_layouts.find({unit, type}); next != supplied_layouts.end())
            work.insert(work.end(), next->second.begin(), next->second.end());
    }
    return false;
}

bool Checker::require_object(TypeId id, Span span, std::string_view use, bool allow_abstract) {
    auto &t = types[id];
    if (!t.object()) {
        d.report(D::err_object_type, span, {t.name, std::string(use)});
        return false;
    }
    if (t.foreign) {
        auto known = options.complete ? options.complete(id, span) : std::nullopt;
        if (!(known ? *known : complete_here(id, span)))
            d.report(D::err_c_incomplete, span, {t.name});
        else if (!t.size)
            d.report(D::err_c_type, span, {t.name, std::string(use)})
                .explain("the target gives this C record a size of zero");
        else
            return true;
        return false;
    }
    if (!t.complete && t.kind == Kind::Array) {
        if (array_type(t.element, t.count, span) == error_type)
            return false;
    } else
        prepare_record(id, span);
    if (d.stopped())
        return false;
    if (!t.complete) {
        auto &msg = d.report(D::err_incomplete_type, span, {std::string(use), t.name});
        if (t.declaration)
            msg.note(D::note_declaration, symbols[t.declaration].span, {t.name});
        return false;
    }
    if (t.abstract && !allow_abstract) {
        d.report(D::err_abstract_value, span, {t.name});
        return false;
    }
    return true;
}

void Checker::check_default(TypeId id, Span site, bool base) {
    auto &t = types[id];
    if (t.kind == Kind::Array) {
        check_default(t.element, site);
        return;
    }
    if (t.kind == Kind::Enum && !t.enumerators.contains(0))
        d.report(D::err_missing_init, site, {t.name, "default initialization without a named zero"})
            .note(D::note_declaration, symbols[t.declaration].span, {t.name});
    if (t.kind == Kind::Record && !t.foreign && !t.is_union && !p.default_init(id))
        explain_default(d.report(D::err_missing_init, site,
                                 {t.name, base ? "the base part" : "default initialization"}),
                        id);
}

// Names the first part that keeps a structure from having a default.
void Checker::explain_default(Diagnostic &message, TypeId id) {
    auto &t = types[id];
    auto note = [&](Span at, std::string reason) {
        message.note(D::note_member_unavailable, at, {t.name, "init", std::move(reason)});
    };
    for (auto init : t.constructors)
        if (!symbols[init].attrs.fieldwise)
            return note(symbols[init].span, "its own inits take arguments");
    if (t.base && !p.default_init(t.base))
        return note(symbols[t.declaration].span,
                    "its base '" + types[t.base].name + "' has no default");
    for (auto field : t.fields) {
        auto &s = symbols[field];
        auto &decl = tree.decls[s.declaration];
        if (s.name == "_" || s.attrs.noinit || decl.value)
            continue;
        auto type = s.type;
        while (types[type].kind == Kind::Array)
            type = types[type].element;
        auto &e = types[type];
        bool record = e.kind == Kind::Record && !e.is_union && !e.foreign;
        auto reason = !decl.mut ? "is fixed and has no initializer"
                      : e.kind == Kind::Enum && !e.enumerators.contains(0) ? "has no name for zero"
                      : record && !p.default_init(type)                    ? "has no default"
                      : record && s.under_aligned ? "is under-aligned, so no init can run on it"
                                                  : nullptr;
        if (reason)
            return note(s.span,
                        "field '" + s.name + "' of type '" + types[s.type].name + "' " + reason);
    }
}

TypeId Checker::array_type(TypeId element, uint64_t count, Span site) {
    if (!require_object(element, site, "array element"))
        return error_type;
    auto id = types.array(element, count);
    auto &t = types[id];
    if (t.complete)
        return id;
    auto &e = types[element];
    if (!e.size || count > object_limit / e.size) {
        d.report(D::err_layout_size, site, {t.name, std::to_string(object_limit)});
        return error_type;
    }
    t.size = e.size * count;
    t.align = e.align;
    t.explicit_align = e.explicit_align;
    t.advanced = e.advanced;
    t.relocatable = e.relocatable;
    t.copyable = e.copyable;
    t.complete = true;
    return id;
}

void Checker::layout_record(TypeId id) {
    auto &t = types[id];
    auto &decl = symbols[t.declaration];
    auto a = decl.attrs;
    auto &base = types[t.base];
    t.advanced =
        bool(t.copy) || bool(t.drop) || a.nocopy || a.norelocate || (t.base && base.advanced);
    t.relocatable = !a.norelocate && (!t.base || base.relocatable);
    t.explicit_align = std::max(a.align, t.base ? base.explicit_align : 0u);
    t.abstract = std::any_of(t.slots.begin(), t.slots.end(),
                             [&](SymbolId slot) { return slot && symbols[slot].attrs.abstract; });
    if (t.abstract && !t.inheritable) {
        for (auto slot : t.slots)
            if (slot && symbols[slot].attrs.abstract)
                d.report(D::err_abstract_leaf, decl.span, {t.name, symbols[slot].name})
                    .note(D::note_declaration, symbols[slot].span, {symbols[slot].name});
    }

    std::vector<foreign::MemberLayout> fields;
    if (t.base)
        fields.push_back({representation(t.base)});
    else if (t.dynamic)
        fields.push_back({c.scalar(foreign::Kind::Pointer, 8)});
    t.open = t.fields.empty() && base.open;
    const size_t first = fields.size();
    uint64_t extent = t.base ? base.size : t.dynamic ? 8 : 0;
    for (auto member : t.fields) {
        auto &field = symbols[member];
        auto &ft = types[field.type];
        if (!t.is_union) {
            t.advanced |= ft.advanced;
            t.relocatable &= ft.relocatable;
        }
        auto explicit_align = std::max(field.attrs.align, ft.explicit_align);
        t.explicit_align = std::max(t.explicit_align, explicit_align);
        auto fail_align = [&](unsigned n) {
            d.report(D::err_alignment, field.span, {std::to_string(n), ft.name, req.target.triple});
        };
        if (field.attrs.align && field.attrs.align < ft.align)
            fail_align(field.attrs.align);
        if (a.pack && explicit_align > a.pack)
            d.report(D::err_pack_alignment, field.span, {std::to_string(a.pack), field.name});
        field.alignment = std::max(field.attrs.align, ft.align);
        if (a.pack)
            field.alignment = std::min(a.pack, field.alignment);
        field.under_aligned = field.alignment < ft.align;
        if (field.under_aligned && ft.advanced)
            d.report(D::err_packed_field, field.span, {"store an Advanced value in", field.name});
        if ((!t.is_union && extent > object_limit - ft.size) || !representation(field.type)) {
            d.report(D::err_layout_size, decl.span, {t.name, std::to_string(object_limit)});
            return;
        }
        extent = t.is_union ? std::max(extent, ft.size) : extent + ft.size;
        // As in C, only the end of a structure can have extra storage.
        const bool tail = t.is_union || member == t.fields.back();
        t.open |= tail && ft.open;
        if (!tail && ft.open)
            p.fixed_member_sizes.emplace(member, ft.size);
        fields.push_back(
            {ft.representation, field.attrs.align, field.attrs.bits, field.name == "_"});
    }
    t.copyable = !t.advanced || bool(t.copy);
    if (d.stopped())
        return;
    if (fields.empty())
        fields.push_back({c.scalar(foreign::Kind::Unsigned, 1)});
    t.representation = c.record(fields, a.pack, a.align, t.is_union);
    auto &layout = c.type(t.representation);
    if (a.align && a.align < layout.align) {
        d.report(D::err_alignment, decl.span, {std::to_string(a.align), t.name, req.target.triple});
        return;
    }
    t.size = layout.size;
    t.align = layout.align;
    if (!t.size && !t.fields.empty() &&
        std::all_of(t.fields.begin(), t.fields.end(),
                    [&](auto field) { return symbols[field].attrs.bits == 0; })) {
        d.report(D::err_bit_field, symbols[t.fields.front()].span,
                 {"_", "zero-width padding alone gives '" + t.name + "' no storage"})
            .explain("remove the padding to declare an empty structure");
        return;
    }
    if (!t.size || t.size > object_limit) {
        d.report(D::err_layout_size, decl.span, {t.name, std::to_string(object_limit)});
        return;
    }
    for (size_t i = 0; i < t.fields.size(); ++i)
        symbols[t.fields[i]].bit_offset = layout.fields.at(i + first).bit_offset;
    t.complete = true;
}
// Calls that hand over a Basic result may build it in aligned temporary
// storage. A direct constructor, including one nested in an array, needs
// the address of the field itself.
bool Checker::runs_init(TypeId type, ExprId value) const {
    if (!value) {
        while (types[type].kind == Kind::Array)
            type = types[type].element;
        return types[type].kind == Kind::Record && !types[type].foreign && !types[type].is_union;
    }
    auto &args = tree.exprs[value].args;
    switch (p.expr(value).op) {
    case Op::Construct:
        return true;
    case Op::Array:
        return std::any_of(args.begin(), args.end(),
                           [&](auto child) { return runs_init(types[type].element, child); });
    case Op::Conditional:
        return runs_init(type, args[1]) || runs_init(type, args[2]);
    default:
        return false;
    }
}

void Checker::check_projection(ExprId id) {
    auto &h = p.expr(id);
    auto &e = tree.exprs[id];
    // A packed union is Basic even when one alternative owns a
    // resource. Replacing that alternative would pass an under-aligned
    // receiver to its destructor and possibly to a result factory.
    if (h.op == Op::Assign || h.op == Op::Take || h.op == Op::LogicalCopy || h.op == Op::Slice) {
        auto source = e.args.front();
        auto &part = p.expr(source);
        if (part.unaligned && types[part.type].advanced)
            d.report(
                D::err_packed_field, where(source),
                {h.op == Op::Assign ? "replace" : "run a lifecycle operation on", text(source)});
    }
    bool address = h.op == Op::Address;
    if (address || (h.op == Op::Function && h.member_call && !h.arrow)) {
        auto operand = e.args.front();
        if (p.expr(operand).unaligned)
            d.report(D::err_packed_field, e.span,
                     {address ? "take the address of" : "call a method on", text(operand)});
    }
}
} // namespace huc::front

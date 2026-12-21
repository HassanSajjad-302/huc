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

void Checker::resolve_offset(ExprId id, TypeId target, foreign::Position view) {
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
        if (record.foreign && !require_c_layout(record, view, part.span, "offset_of"))
            return;
        if (!layout(target, e.span, true))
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
}

bool Checker::require_c_layout(const Type &t, foreign::Position view, Span span,
                               std::string_view use) {
    if (!c.complete(t.foreign, view))
        d.report(D::err_c_incomplete, span, {t.name});
    else if (!t.size)
        d.report(D::err_c_type, span, {t.name, std::string(use)})
            .explain("the target gives this C record a size of zero");
    else
        return true;
    return false;
}

void Checker::require_object(TypeId id, Span span, std::string use, bool allow_abstract) {
    if (id == error_type || !id)
        return;
    auto &t = types[id];
    if (!t.object()) {
        d.report(D::err_object_type, span, {t.name, use});
        return;
    }
    if (t.foreign) {
        require_c_layout(t, boundary, span, use);
        return;
    }
    if (!t.complete || t.declaration) {
        // Even a complete object may be an abstract base, but can still be
        // constructed as the base subobject of its derived type.
        auto verify = [this, id, span, use, allow_abstract]() {
            auto &type = types[id];
            if (!layout(id, span, true)) {
                if (!type.foreign && !d.failed())
                    d.report(D::err_incomplete_type, span, {use, type.name});
                return;
            }
            if (type.abstract && !allow_abstract)
                d.report(D::err_abstract_value, span, {type.name});
        };
        if (!t.complete)
            pending.emplace_back(verify);
        else
            verify();
    }
}

void Checker::check_default(TypeId id, Span site, bool base) {
    if (!id || id == error_type)
        return;
    auto &t = types[id];
    if (t.kind == Kind::Array) {
        check_default(t.element, site);
        return;
    }
    if (t.kind == Kind::Enum && !t.enumerators.contains(0))
        d.report(D::err_missing_init, site, {t.name, "default initialization without a named zero"})
            .note(D::note_declaration, symbols[t.declaration].span, {t.name});
    if (t.kind != Kind::Record || t.foreign || t.is_union)
        return;
    auto verify = [this, id, site, base] {
        if (!p.default_init(id))
            d.report(D::err_missing_init, site,
                     {types[id].name, base ? "the base part" : "default initialization"});
    };
    if (t.sealed)
        verify();
    else
        pending.push_back(verify);
}

bool Checker::layout(TypeId id, Span use, bool require) {
    if (!id || id == error_type)
        return false;
    Type &t = types[id];
    if (t.complete)
        return true;
    // Each C layout use was checked in its original C context. A later
    // attempt to finish a containing type cannot provide a new definition.
    if (t.foreign)
        return false;
    if (t.kind == Kind::Record && !t.sealed) {
        if (require)
            d.report(D::err_incomplete_type, use, {"object layout", t.name})
                .note(D::note_declaration, symbols[t.declaration].span, {t.name});
        return false;
    }
    if (layouts[id] == 1) {
        if (require)
            d.report(D::err_recursive_layout, use, {t.name, t.name});
        return false;
    }
    Depth limit(*this);
    if (nesting > 256) {
        d.report(D::err_nesting_limit, use, {"layout", "256"});
        return false;
    }
    layouts[id] = 1;
    if (t.kind == Kind::Array) {
        auto &e = types[t.element];
        if (layout(t.element, use, require) && e.object()) {
            if (e.size == 0 || t.count > object_limit / e.size) {
                d.report(D::err_layout_size, use, {t.name, std::to_string(object_limit)});
            } else {
                t.size = e.size * t.count;
                t.align = e.align;
                t.explicit_align = e.explicit_align;
                t.advanced = e.advanced;
                t.relocatable = e.relocatable;
                t.copyable = e.copyable;
                t.complete = true;
            }
        }
    } else if (t.kind == Kind::Record) {
        bool ok = !t.base || layout(t.base, use, require);
        for (auto sym : t.fields) {
            auto &field = symbols[sym];
            if (!layout(field.type, field.span, require) || !types[field.type].object())
                ok = false;
        }
        if (ok)
            layout_record(id);
    }
    layouts[id] = 0;
    return t.complete;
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
        if (field.attrs.bits) {
            auto n = *field.attrs.bits;
            bool valid =
                (ft.kind == Kind::Integer && field.type != char_type) || ft.kind == Kind::Bool;
            unsigned max = ft.kind == Kind::Bool ? 1 : ft.size * 8;
            if (!valid || n > max || (!n && field.name != "_")) {
                d.report(D::err_bit_field, field.span, {field.name, "invalid field type or width"});
                return;
            }
        } else if (field.name == "_") {
            d.report(D::err_reserved_name, field.span, {"_", "a named field"});
            return;
        }
        if ((!t.is_union && extent > object_limit - ft.size) || !representation(field.type)) {
            d.report(D::err_layout_size, decl.span, {t.name, std::to_string(object_limit)});
            return;
        }
        extent = t.is_union ? std::max(extent, ft.size) : extent + ft.size;
        fields.push_back(
            {ft.representation, field.attrs.align, field.attrs.bits, field.name == "_"});
    }
    t.copyable = !t.advanced || bool(t.copy);
    if (fields.empty())
        fields.push_back({c.scalar(foreign::Kind::Unsigned, 1)});
    if (d.failed() &&
        !std::all_of(fields.begin(), fields.end(), [](auto &member) { return bool(member.type); }))
        return;
    t.representation = c.record(fields, a.pack, a.align, t.is_union);
    auto &layout = c.type(t.representation);
    if (a.align && a.align < layout.align)
        d.report(D::err_alignment, decl.span, {std::to_string(a.align), t.name, req.target.triple});
    t.size = layout.size;
    t.align = layout.align;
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

// Methods in a record can refer to its earlier fields before Clang knows
// the final offsets. Recompute access alignment after completion. Syntax
// nodes are stored in postorder, so each projection sees its base first.
void Checker::check_projections() {
    for (uint32_t i = 0; i < p.exprs.size(); ++i) {
        ExprId id{i};
        auto &h = p.expr(id);
        if (!h.checked || h.type == error_type)
            continue;
        auto &e = tree.exprs[id];
        if (h.op == Op::Field || h.op == Op::Index || (h.member_call && h.op == Op::Function)) {
            h.unaligned = !h.arrow && p.expr(e.args.front()).unaligned;
            if (h.op == Op::Field)
                h.unaligned |= symbols[h.symbol].under_aligned;
        }
        // A packed union is Basic even when one alternative owns a
        // resource. Replacing that alternative would pass an under-aligned
        // receiver to its destructor and possibly to a result factory.
        if (h.op == Op::Assign || h.op == Op::Take || h.op == Op::LogicalCopy ||
            h.op == Op::Slice) {
            auto source = e.args.front();
            auto &part = p.expr(source);
            if (part.unaligned && types[part.type].advanced)
                d.report(D::err_packed_field, where(source),
                         {h.op == Op::Assign ? "replace" : "run a lifecycle operation on",
                          text(source)});
        }
        bool address = h.op == Op::Address;
        if (address || (h.op == Op::Function && h.member_call && !h.arrow)) {
            auto operand = e.args.front();
            if (p.expr(operand).unaligned)
                d.report(D::err_packed_field, e.span,
                         {address ? "take the address of" : "call a method on", text(operand)});
        }
    }
}
} // namespace huc::front

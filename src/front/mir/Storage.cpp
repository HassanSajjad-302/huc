#include "front/mir/Builder.h"
#include <algorithm>

namespace huc::mir {
using front::Kind;
using front::Op;

// A field declaration, unlike a source expression or byte offset, is
// unambiguous across repeated projections. The base has its own level.
PlaceId Body::part(const Program &p, PlaceId owner, SymbolId field, Span site) {
    if (field)
        while (places[owner].type != p.symbols[field].owner)
            owner = part(p, owner, {}, site);
    auto &id = parts[owner][field];
    if (id)
        return id;
    auto &parent = places[owner];
    auto type = field ? p.symbols[field].type : p.types[parent.type].base;
    auto align = std::min(parent.align, p.types[type].align);
    id = places.add({type, Storage::Projection, site, field, align});
    places[id].parent = owner;
    places[id].is_volatile = parent.is_volatile || (field && p.symbols[field].volatile_);
    return id;
}

std::string Body::name(const Program &p, PlaceId slot) const {
    auto &s = places[slot];
    if (s.parent) {
        auto prefix = name(p, s.parent);
        return s.symbol ? prefix + "." + p.symbols[s.symbol].name : prefix;
    }
    return s.symbol ? p.symbols[s.symbol].name : "temporary";
}

PlaceId Builder::variable(SymbolId id, Span where) {
    if (auto it = body.bindings.find(id); it != body.bindings.end())
        return it->second;
    auto &s = p.symbols[id];
    if (s.kind != front::SymbolKind::Global)
        throw CompilerError("MIR", "unbound local " + s.name, where);
    auto result = add(s.type, Storage::Global, where, id);
    auto &slot = body.places[result];
    slot.is_volatile = s.volatile_;
    slot.align = s.alignment;
    body.bindings.emplace(id, result);
    return result;
}
PlaceId Builder::address(PlaceId slot, Span site, TypeId ptr) {
    auto result = temporary(ptr ? ptr : types.pointer(type(slot), true), site);
    emit(Code::Address, site, result, slot);
    return result;
}
PlaceId Builder::indirect(PlaceId ptr, Span site) {
    auto result = add(types[type(ptr)].element, Storage::Projection, site);
    emit(Code::Deref, site, result, ptr);
    return result;
}
PlaceId Builder::subobject(PlaceId base, TypeId t, uint64_t offset, Span site) {
    auto result = add(t, Storage::Projection, site);
    auto &part = body.places[result];
    part.align = std::min(part.align, body.places[base].align);
    part.is_volatile = body.places[base].is_volatile;
    emit(Code::Field, site, result, base).bits = offset;
    return result;
}
PlaceId Builder::field(PlaceId base, SymbolId member, Span site) {
    auto &s = p.symbols[member];
    auto id = subobject(base, s.type, s.bit_offset / 8, site);
    auto &slot = body.places[id];
    slot.symbol = member;
    slot.align = std::min(slot.align, s.alignment);
    slot.first_bit = s.bit_offset % 8;
    slot.bit_width = s.attrs.bits.value_or(0);
    slot.is_volatile |= s.volatile_;
    return id;
}
PlaceId Builder::indexed(PlaceId base, PlaceId n, Span site, bool ptr, ExprId subscript) {
    auto element = types[type(base)].element;
    auto id = add(element, Storage::Projection, site);
    if (!ptr) {
        body.places[id].align = std::min(body.places[base].align, types[element].align);
        body.places[id].is_volatile = body.places[base].is_volatile;
    }
    auto &op = emit(Code::Index, site, id, base, n);
    op.bits = ptr;
    op.subscript = subscript;
    return id;
}

PlaceId Builder::place(ExprId id, bool whole) {
    auto &h = p.expr(id);
    auto &e = tree.exprs[id];
    auto arg = [&] { return e.args.front(); };
    switch (h.op) {
    case Op::Variable:
    case Op::Old: {
        auto slot = h.op == Op::Variable ? variable(h.symbol, e.span) : saved.at(id);
        if (!whole && tracked(slot))
            emit(Code::Use, e.span, slot).text = "use";
        return slot;
    }
    case Op::Deref:
        return indirect(value(arg()), e.span);
    case Op::Field: {
        if (h.arrow)
            return field(indirect(value(arg()), e.span), h.symbol, e.span);
        auto parent = place(arg(), true);
        if (direct(parent))
            emit(Code::Select, span(arg()), parent).text = "select a field of";
        auto &base = body.places[parent];
        if (direct(parent) && base.storage != Storage::Temporary && types[base.type].advanced &&
            types[h.type].advanced) {
            auto slot = body.part(p, parent, h.symbol, e.span);
            if (!whole)
                emit(Code::Use, e.span, slot).text = "use";
            return slot;
        }
        return field(parent, h.symbol, e.span);
    }
    case Op::Index: {
        auto parent = h.arrow ? value(arg()) : place(arg());
        auto n = value(e.args[1]);
        return indexed(parent, n, e.span, h.arrow, e.args[1]);
    }
    default:
        return value(id); // materialize a temporary for observation
    }
}

void Builder::set_table(PlaceId id, Span span) {
    if (types[type(id)].dynamic)
        emit(Code::SetTable, span, id);
}

PlaceId Builder::save_table(PlaceId id, Span span, bool inexact) {
    if (!inexact || !types[type(id)].dynamic)
        return {};
    auto table = temporary(front::usize_type, span);
    emit(Code::ReadTable, span, table, id);
    return table;
}
void Builder::store(PlaceId dest, PlaceId from, Span site, bool move, bool exact) {
    if (dest == from && !move)
        return;
    emit(move ? Code::Relocate : Code::Copy, site, dest, from);
    if (!exact)
        set_table(dest, site);
}
PlaceId Builder::scalar(TypeId type, uint64_t bits, Span where) {
    auto id = temporary(type, where);
    emit(Code::Value, where, id).bits = bits;
    return id;
}

// Array sizes are source values. Keep MIR and native code bounded even for
// multi-megabyte arrays; the loop optimizer may unroll small ones.
void Builder::repeat(TypeId array, Span site, bool reverse,
                     const std::function<void(PlaceId)> &element) {
    auto count = types[array].count;
    auto start = scalar(front::usize_type, reverse ? count : 0, site);
    auto finish = scalar(front::usize_type, reverse ? 0 : count, site);
    auto one = scalar(front::usize_type, 1, site);
    auto head = block(), step = block(), exit = block();
    jump(head, site);
    current = head;
    auto cond = temporary(front::bool_type, site);
    emit(Code::Binary, site, cond, start, finish).text = "!=";
    branch(cond, step, exit, site);
    current = step;
    if (reverse)
        emit(Code::Binary, site, start, start, one).text = "-";
    element(start);
    if (!reverse)
        emit(Code::Binary, site, start, start, one).text = "+";
    jump(head, site);
    current = exit;
}

void Builder::default_init(PlaceId dest, Span site) {
    Depth guard(*this, site);
    auto id = type(dest);
    auto &t = types[id];
    if (t.native_union())
        return; // The binding starts active, with no member selected or written.
    if (t.kind == Kind::Record && !t.foreign) {
        auto init = p.default_init(id);
        if (!init)
            throw CompilerError("default initialization", "missing initializer for " + t.name,
                                site);
        invoke(init, {}, {address(dest, site)}, site);
    } else if (t.kind == Kind::Array) {
        auto elem = t.element;
        while (types[elem].kind == Kind::Array)
            elem = types[elem].element;
        if (types[elem].native_union())
            return;
        if (types[elem].kind == Kind::Record && !types[elem].foreign) {
            repeat(id, site, false, [&](PlaceId i) { default_init(indexed(dest, i, site), site); });
        } else
            emit(Code::Zero, site, dest);
    } else
        emit(Code::Zero, site, dest);
}
void Builder::copy(PlaceId dest, PlaceId source, Span site) {
    Depth guard(*this, site);
    auto id = type(dest);
    auto &t = types[id];
    if (!t.advanced) {
        store(dest, source, site, false, false);
        return;
    }
    if (t.kind == Kind::Array) {
        repeat(id, site, false, [&](PlaceId i) {
            auto target = indexed(dest, i, site);
            auto input = indexed(source, i, site);
            copy(target, input, site);
        });
    } else
        invoke(t.copy, dest, {address(source, site, types.pointer(id, false))}, site);
}

void Builder::initialize_fields(SymbolId id) {
    auto &f = p.symbols[id];
    auto &t = types[f.owner];
    auto self = body.params.front();
    if (t.self)
        body.bindings.emplace(t.self, self);
    if (!t.base)
        set_table(self, f.span);
    for (auto &entry : f.initializers) {
        if (entry.parameter)
            continue; // built directly by the caller
        auto site = entry.field ? p.symbols[entry.field].span : f.span;
        auto target =
            entry.field ? field(self, entry.field, site) : subobject(self, t.base, 0, site);
        if (entry.value) {
            begin_expression(entry.value);
            if (entry.field && p.symbols[entry.field].under_aligned &&
                types[type(target)].aggregate()) {
                // A callee's result storage must meet the ABI alignment
                // even when the receiving Basic field does not.
                auto aligned = temporary(type(target), site);
                build(entry.value, aligned);
                store(target, aligned, site);
            } else
                build(entry.value, target);
            finish_expression(site);
        } else
            default_init(target, site);
        if (!entry.field)
            set_table(self, site);
    }
}

void Builder::drop_part(PlaceId src, Span site) {
    auto &t = types[type(src)];
    set_table(src, site);
    if (t.drop)
        invoke(t.drop, {}, {address(src, site)}, site);
    for (auto it = t.fields.rbegin(); it != t.fields.rend(); ++it) {
        auto &field_decl = p.symbols[*it];
        if (types[field_decl.type].advanced) {
            auto part = field(src, *it, field_decl.span);
            emit(Code::Drop, field_decl.span, part);
        }
    }
}

Body Builder::destructor(TypeId id) {
    auto &t = types[id];
    body.role = Role::Destructor;
    body.destroyed = id;
    auto site = t.declaration ? p.symbols[t.declaration].span : Span{};
    body.span = site;
    auto receiver = add(id, Storage::Receiver, site);
    body.params.push_back(receiver);
    if (t.kind == Kind::Array) {
        repeat(id, site, true, [&](PlaceId n) {
            auto element = indexed(receiver, n, site);
            emit(Code::Drop, site, element);
        });
    } else {
        drop_part(receiver, site);
        if (t.base && types[t.base].advanced) {
            auto base = subobject(receiver, t.base, 0, site);
            emit(Code::Drop, site, base);
        }
    }
    end({End::Return, site});
    return std::move(body);
}

void Builder::slice(ExprId id, PlaceId dest) {
    auto &e = tree.exprs[id];
    auto src = place(e.args.front());
    auto &target = types[type(dest)];
    auto sub = src;
    bool advanced = types[type(src)].advanced;
    while (type(sub) != type(dest)) {
        if (advanced)
            drop_part(sub, e.span);
        sub = subobject(sub, types[type(sub)].base, 0, e.span);
    }
    store(dest, sub, e.span, target.advanced, false);
    if (advanced)
        end_lifetime(src, e.span);
}
} // namespace huc::mir

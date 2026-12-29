#include "front/sema/Constants.h"
#include <algorithm>
#include <llvm/ADT/ArrayRef.h>
#include <llvm/ADT/STLExtras.h>
#include <llvm/ADT/SmallVector.h>

namespace huc::front::constant {
using Data = InitialData;

// Each array element has exactly its declared size. Elsewhere an open
// type may extend to the end of the available storage.
Bounds Object::extent(const Types &types) const {
    auto &t = types[type];
    if (t.open && array_element != type)
        return {start, bounds ? bounds->end : std::nullopt};
    return {start, start + t.size};
}

// Only an object that C defines can be longer than its type.
std::optional<Bounds> Evaluator::storage(SymbolId id) const {
    auto &s = p.symbols[id];
    auto &t = types[s.type];
    if (!t.size && t.kind != Kind::Array)
        return {};
    return s.foreign ? Object{s.type}.extent(types) : Bounds{0, t.size};
}

// A missing field selects the base. Only the last part of an object can
// have extra storage, including when the derived type has a tail of its own.
Object Object::member(const Program &p, SymbolId field) const {
    auto &owner = p.types[type];
    auto id = field ? p.symbols[field].type : owner.base;
    auto &t = p.types[id];
    auto at = start + (field ? p.symbols[field].bit_offset / 8 : 0);
    Bounds range{at, at + t.size};
    if (t.open && (field || owner.fields.empty())) {
        if (auto it = p.fixed_member_sizes.find(field); it != p.fixed_member_sizes.end())
            range.end = at + it->second;
        else
            range.end = extent(p.types).end;
    }
    if (!field && bounds && bounds->end && range.end)
        range.end = std::min(*bounds->end, *range.end);
    return {id, t.kind == Kind::Array ? t.element : TypeId{}, at, range};
}

namespace {
// Follow only parts that can contain the requested address. An array
// contributes one element, regardless of its length. Unions can reach a
// part by several paths, including one that supplies a wider array.
std::optional<Object> find_part(const Program &p, llvm::ArrayRef<Object> roots, uint64_t offset,
                                TypeId wanted, std::optional<Bounds> source) {
    llvm::SmallVector<Object, 4> work;
    std::optional<Object> found;
    auto add = [&](Object part) {
        auto &t = p.types[part.type];
        if (offset < part.start || (!t.open && offset - part.start >= t.size))
            return;
        if (offset == part.start && p.types.derived(part.type, wanted)) {
            // A cast can recover an enclosing range. Only selecting a
            // base of that object can then make the range smaller.
            if (part.bounds && (!source || !part.bounds->contains(*source)))
                return;
            while (part.type != wanted)
                part = part.member(p);
            // A known field offset can lead back to its owner, never to
            // the previous element. Check before restoring the array range.
            if (source && offset < source->begin && !part.extent(p.types).contains(*source))
                return;
            if (!found || !part.bounds || (found->bounds && part.bounds->contains(*found->bounds)))
                found = part;
        } else if (t.aggregate() && !llvm::is_contained(work, part))
            work.push_back(part);
    };
    for (auto &root : roots)
        add(root);
    for (size_t i = 0; i < work.size(); ++i) {
        const auto part = work[i];
        auto &t = p.types[part.type];
        if (t.kind == Kind::Array && p.types[t.element].size) {
            auto stride = p.types[t.element].size;
            auto start = offset - (offset - part.start) % stride;
            add({t.element, t.element, start, part.extent(p.types)});
        }
        if (t.base)
            add(part.member(p));
        for (auto field : t.fields)
            if (p.types[p.symbols[field].type].aggregate())
                add(part.member(p, field));
    }
    return found;
}
} // namespace

// A typed view can supply an enclosing object even when the declared
// storage has a different type. A cast cannot supply missing bytes.
Object Evaluator::project(Value &v, TypeId type) const {
    auto object = v.object(type);
    if (collecting_views && (!v.bounds || v.bounds->contains(v.data.bits, types[type].size)) &&
        !llvm::is_contained(v.views, object))
        v.views.push_back(object);
    return object;
}

void Value::add_bytes(const Types &types, uint64_t delta) {
    data.bits += delta;
    if (!delta || data.symbolic())
        return;
    // An integer address can move to another block of device registers.
    // Beyond an unnamed pointee the surrounding storage is unknown.
    if (bounds) {
        if (known_storage || bounds->contains(data.bits, 1) || views.empty())
            return;
        for (auto &view : views)
            if (data.bits - view.start < types[view.type].size)
                return;
    }
    bounds.reset();
    array_element = {};
    views.clear();
    if (!known())
        data.bits = 0; // Future offsets are relative to the new, unknown address.
}

void Evaluator::cast_pointer(Value &v, TypeId from, TypeId to) const {
    if (from == to)
        return;
    auto at = v.data.bits;
    if (v.bounds && v.bounds->end && at >= *v.bounds->end)
        return; // A cast cannot turn a one-past address into the next object.
    // Before the current range only an actual enclosing object can
    // establish new bounds. An intervening cast proves nothing.
    if (v.bounds && at < v.bounds->begin)
        from = {};
    if (types[from].aggregate())
        project(v, from);
    if (!to)
        return;

    // A view of a single row is bounded by that row. A flat view of
    // the entire matrix retains the full range.
    if (types[from].kind == Kind::Array && types[from].element == to) {
        if (v.bounds && v.bounds->contains(at, types[from].size))
            v.bounds = v.object(from).extent(types);
        v.array_element = to;
        return;
    }
    if (!types[to].aggregate())
        return;
    if (types.derived(from, to)) {
        auto part = v.object(from);
        while (part.type != to)
            part = part.member(p);
        v.select(part);
        return;
    }
    if (auto part = find_part(p, v.views, at, to, v.bounds)) {
        v.select(*part);
        return;
    }
    // A typed view can itself be the first field of a larger object.
    // A subtraction must lead back to this view of the field and leave
    // room for the enclosing object wherever the capacity is known.
    for (auto &view : v.views) {
        if (!v.bounds || at != view.start || (view.bounds && !view.bounds->contains(*v.bounds)))
            continue;
        if (at < v.bounds->begin && (!view.extent(types).contains(*v.bounds) ||
                                     (view.bounds && !view.bounds->contains(at, types[to].size))))
            continue;
        if (find_part(p, Object{to}, 0, view.type, Bounds{0, 0})) {
            v.bounds = view.bounds;
            v.array_element = {};
        }
    }
}

bool Evaluator::recovers_object(ExprId array, const Integer &offset, TypeId target) {
    if (!offset.fits(64, true))
        return false;
    collecting_views = checking_operations = true;
    auto v = address(array, false);
    collecting_views = checking_operations = false;
    if (!v.bounds)
        return false;
    auto before = v.bounds;
    v.add_bytes(types, offset.low_bits());
    cast_pointer(v, {}, target);
    return v.bounds != before;
}

// The alignment of a named local or global is known even before its address is.
bool Evaluator::misaligned(const Value &pointer, unsigned align) const {
    auto &data = pointer.data;
    if (data.kind == Data::Symbol)
        align = std::min(align, p.symbols[data.symbol].alignment);
    else if (!pointer.known() || data.kind == Data::String)
        return false;
    return data.bits % align != 0;
}

Value Evaluator::advance(ExprId id, Value base, const Value &amount, uint64_t stride, bool subtract,
                         bool end_allowed) {
    auto &e = tree.exprs[id];
    const bool subscript = e.kind == syntax::Expr::Index;
    const bool array = subscript && !p.expr(id).arrow;
    if (array)
        base.array_element = p.expr(id).type;
    // A null pointer cannot be offset, even by a runtime index.
    if (base.known() && !base.data.symbolic() && !base.data.bits)
        base = invalid(id, "pointer arithmetic on a null pointer");
    if (!amount.known())
        return {std::max(amount.form, base.form), {}, {}, base.array_element, base.known_storage};
    if (amount.data.symbolic())
        return runtime(e.op.span, "an offset needs unresolved address bits");
    if (!base.bounds && amount.data.bits)
        base.views.clear();
    if (!array && !base.located())
        return base;

    auto n = number(amount);
    auto index = Integer::from_bits(n.bits, n.format.width, n.format.is_signed);
    if (subtract)
        index = index.negate();
    auto bad_index = [&](uint64_t before, std::optional<uint64_t> after) {
        auto range = (before ? "-" + std::to_string(before) : "0") + "..";
        if (after)
            range += (end_allowed ? "=" : "") + std::to_string(*after);
        issues.push_back({id,
                          D::err_constant_index,
                          where(e.args[1]),
                          {index.str(), range},
                          std::string(sources.text(where(e.args[0])))});
        // Keep the startup classification of a global. During warning
        // collection stop this path so a cast cannot report it again.
        return Value{checking_operations ? Form::Undefined : std::max(base.form, Form::Undefined)};
    };
    if (array && stride) {
        auto &t = types[type(e.args[0])];
        // Start a new interval at every array dimension, even when the
        // array itself was selected inside a larger one.
        if (base.bounds || (base.known() && base.data.symbolic()))
            base.bounds = base.object(type(e.args[0])).extent(types);
        std::optional<uint64_t> length;
        if (!t.open)
            length = t.count;
        else if (base.bounds && base.bounds->end && base.bounds->contains(base.data.bits))
            length = (*base.bounds->end - base.data.bits) / stride;
        const auto i = index.low_bits();
        if (!index.fits(64, false) || (length && (i > *length || (!end_allowed && i == *length))))
            return bad_index(0, length);
    }
    if (!base.located())
        return base;
    // Only a known base needs a byte offset. Multiply before narrowing
    // so an invalid index cannot wrap back into the object.
    auto distance = index.apply("*", Integer::from_bits(stride, 64, false));
    auto at = Integer::from_bits(base.data.bits, 64, false).apply("+", distance);
    auto off = at.low_bits();
    bool outside = !at.fits(64, false);
    if (base.bounds)
        outside |= !base.bounds->contains(base.data.bits) ||
                   !base.bounds->contains(off, end_allowed ? 0 : stride);
    if (outside) {
        if (subscript && base.bounds && stride && base.bounds->contains(base.data.bits)) {
            auto before = (base.data.bits - base.bounds->begin) / stride;
            std::optional<uint64_t> after;
            if (auto end = base.bounds->end)
                after = (*end - base.data.bits) / stride;
            return bad_index(before, after);
        }
        return invalid(id, "pointer offset " + index.str() + " outside the object");
    }
    base.data.bits = off;
    if (subscript && !array && misaligned(base, types[p.expr(id).type].align))
        return invalid(id, "misaligned pointer subscript");
    return base;
}

Value Evaluator::access(ExprId id, Value pointer) {
    if (!pointer.located())
        return pointer;
    auto &object = types[types[pointer.data.type].element];
    auto offset = pointer.data.bits;
    if (pointer.known() && !pointer.data.symbolic() && !offset)
        return invalid(id, "access through a null pointer");
    if (misaligned(pointer, object.align))
        return invalid(id, "misaligned access to '" + object.name + "'");
    if (pointer.bounds && !pointer.bounds->contains(offset, object.size))
        return invalid(id, "access outside the object");
    return pointer;
}

Value Evaluator::address(ExprId id, bool end_allowed) {
    auto &h = p.expr(id);
    auto &e = tree.exprs[id];
    auto &t = types[h.type];
    if (h.op == Op::Variable) {
        auto &s = p.symbols[h.symbol];
        if (s.kind != SymbolKind::Global && (!checking_operations || s.borrowed()))
            return runtime(e.span, llvm::Twine("use of '") + s.name + "'");
        if (s.thread_local_storage)
            return runtime(e.span,
                           llvm::Twine("address of C thread-local object '") + s.name + "'");
        auto form = s.kind == SymbolKind::Global ? Form::Known : Form::Runtime;
        Value result{form, {Data::Symbol, h.type, 0, h.symbol}, storage(h.symbol)};
        result.known_storage = true;
        if (t.kind == Kind::Array)
            result.array_element = t.element;
        if (collecting_views && t.aggregate())
            result.views.push_back(result.object(h.type));
        return result;
    }
    if (h.op == Op::Index) {
        auto base = h.arrow ? value(e.args[0]) : address(e.args[0], false);
        auto index = value(e.args[1]);
        return advance(id, std::move(base), index, t.size, false, end_allowed);
    }
    if (h.op == Op::Deref || h.op == Op::Field) {
        auto pointer = h.op == Op::Deref || h.arrow;
        auto base = pointer ? access(id, value(e.args[0])) : address(e.args[0], false);
        if (h.op == Op::Deref || base.form == Form::Undefined ||
            (!base.known() && !checking_operations))
            return base;
        auto object = pointer ? types[type(e.args[0])].element : type(e.args[0]);
        auto part = project(base, object);
        while (part.type != p.symbols[h.symbol].owner)
            part = part.member(p);
        base.select(part.member(p, h.symbol));
        return base;
    }
    value(id);
    auto temporary = runtime(e.span, "address of a temporary");
    if (checking_operations && t.aggregate()) {
        temporary.bounds = Bounds{0, t.size};
        temporary.known_storage = true;
        if (collecting_views)
            temporary.views.push_back(temporary.object(h.type));
    }
    return temporary;
}

// Compare with another address, or with zero for a truth test. A
// nonzero addend can require the final bits, even for a strong symbol.
// The end of one object may coincide with the start of another.
bool Evaluator::may_meet(const InitialData &x, const InitialData &y) const {
    if (!x.symbolic() ||
        (x.kind == Data::Symbol && p.symbols[x.symbol].kind == SymbolKind::Function))
        return x.bits != 0;
    auto size = x.kind == Data::String ? x.bytes.size() + 1 : types[p.symbols[x.symbol].type].size;
    return x.bits > size || (x.bits == size && y.symbolic() && !y.bits);
}

Value Evaluator::address_operation(ExprId id, const Value &left, const Value &right) {
    auto &e = tree.exprs[id];
    auto &op = e.op.text;
    auto result = p.expr(id).type;
    auto &a = left.data, &b = right.data;
    auto &ta = types[a.type], &tb = types[b.type];
    auto unresolved = [&] {
        return runtime(e.op.span, "the operation needs the final address bits");
    };

    auto identity = [&](SymbolId id) {
        return id && p.symbols[id].link_symbol ? p.symbols[id].link_symbol : id;
    };
    bool same = a.kind == b.kind && identity(a.symbol) == identity(b.symbol) &&
                (a.kind != Data::String || a.bytes == b.bytes);
    if (!same && a.kind == Data::Symbol && b.kind == Data::Symbol &&
        (p.symbols[a.symbol].foreign_alias || p.symbols[b.symbol].foreign_alias))
        return unresolved();
    if (op == "==" || op == "!=") {
        if (!same) {
            if (can_be_absent(a) || can_be_absent(b))
                return runtime(e.op.span, "a weak C symbol can be absent");
            // Classification must not depend on the backend's choice of
            // literal storage. A cast to usize preserves both origins.
            if (a.kind == Data::String && b.kind == Data::String)
                return runtime(e.op.span, "comparison of addresses from different string literals");
            if (may_meet(a, b) || may_meet(b, a))
                return unresolved();
        } else if (ta.is_signed != tb.is_signed)
            return unresolved();
        return Value::scalar(bool_type, (same && a.bits == b.bits) == (op == "=="));
    }

    if (ta.kind == Kind::Integer || tb.kind == Kind::Integer) {
        // The base cancels in an unsigned address difference even when
        // each numeric address is still unknown. Numeric ordering needs
        // more care: offsets outside the object could have wrapped.
        if (!same || ta.is_signed != tb.is_signed)
            return unresolved();
        if (op == "-" && !types[result].is_signed)
            return Value::scalar(result, a.bits - b.bits);
        auto inside = [](const Value &v) {
            return v.bounds && v.bounds->end && v.bounds->contains(v.data.bits);
        };
        if (result == bool_type && !ta.is_signed && inside(left) && inside(right))
            return Value::scalar(result, number(left).binary(op, number(right)).bits);
        return unresolved();
    }
    if (!same)
        return invalid(id, op == "-" ? "subtraction of unrelated pointers"
                                     : "ordering of unrelated pointers");
    if (op == "-") {
        // The two views can have different bounds. A byte view of the
        // whole object can also measure the offset of a field.
        auto common = [&](const Value &whole, const Value &part) {
            return whole.bounds->contains(*part.bounds) &&
                   (ta.element == char_type || ta.element == builtin(Builtin::U8) ||
                    part.bounds->contains(whole.data.bits));
        };
        if ((left.bounds && !left.bounds->contains(a.bits)) ||
            (right.bounds && !right.bounds->contains(b.bits)) ||
            (left.bounds && right.bounds && !common(left, right) && !common(right, left)))
            return invalid(id, "subtraction outside a common array");
        auto diff = static_cast<int64_t>(a.bits - b.bits);
        auto stride = static_cast<int64_t>(types[ta.element].size);
        if (!stride || diff % stride)
            return invalid(id, "invalid pointer difference");
        return Value::scalar(result, static_cast<uint64_t>(diff / stride));
    }
    return Value::scalar(bool_type, number(left).binary(op, number(right)).bits);
}
} // namespace huc::front::constant

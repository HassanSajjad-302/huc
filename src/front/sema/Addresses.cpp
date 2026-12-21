#include "front/sema/Constants.h"
#include <algorithm>

namespace huc::front::constant {
using Data = InitialData;

// A cast itself is unchecked. For a subsequent projection, diagnose only
// misalignment that is certain before the linker places the object.
bool Evaluator::misaligned(const Value &pointer, unsigned align) const {
    auto &data = pointer.data;
    if (data.kind == Data::Symbol)
        align = std::min(align, p.symbols[data.symbol].alignment);
    else if (data.kind == Data::String)
        align = 1;
    return data.bits % align != 0;
}

Value Evaluator::advance(ExprId id, Value base, const Value &amount, uint64_t stride, bool subtract,
                         bool end_allowed) {
    auto &e = tree.exprs[id];
    if (!amount.known())
        return {std::max(amount.form, base.form)};
    if (amount.data.symbolic())
        return runtime(e.op.span, "an offset needs unresolved address bits");

    // Multiply before narrowing. An out-of-range index cannot become
    // valid by wrapping to an offset inside the array.
    auto n = number(amount);
    auto index = Integer::from_bits(n.bits, n.format.width, n.format.is_signed);
    if (subtract)
        index = index.negate();
    auto distance = index.apply("*", Integer(std::to_string(stride)));
    bool subscript = e.kind == syntax::Expr::Index;
    bool array = subscript && !p.expr(id).arrow;
    if (array && stride) {
        auto &t = types[type(e.args[0])];
        p.checked_indices.insert(id);
        if (!index.fits(64, false) || index.low_bits() > t.count ||
            (!end_allowed && index.low_bits() == t.count)) {
            auto range = (end_allowed ? "0..=" : "0..") + std::to_string(t.count);
            issues.push_back({D::err_constant_index,
                              where(e.args[1]),
                              {index.str(), range},
                              std::string(sources.text(where(e.args[0])))});
            return {std::max(base.form, Form::Undefined)};
        }
        // Start a new interval at every array dimension, even when the
        // array itself was selected inside a larger one.
        if (base.known() && base.data.symbolic())
            base.bounds = Bounds{base.data.bits, base.data.bits + t.size};
    }
    if (!base.known())
        return base;
    auto at = Integer(std::to_string(base.data.bits)).apply("+", distance);
    auto off = at.low_bits();
    bool outside = !at.fits(64, false);
    if (base.bounds) {
        auto [begin, end] = *base.bounds;
        outside |= base.data.bits < begin || base.data.bits > end || off < begin || off > end ||
                   (!end_allowed && (off >= end || stride > end - off));
    } else if (!base.data.symbolic() && !base.data.bits)
        outside = true;
    if (outside) {
        if (subscript) {
            auto range = std::string("the pointed-to object");
            if (base.bounds && stride && base.data.bits >= base.bounds->begin &&
                base.data.bits <= base.bounds->end) {
                auto before = (base.data.bits - base.bounds->begin) / stride;
                auto after = (base.bounds->end - base.data.bits) / stride;
                range = (before ? "-" + std::to_string(before) : "0") +
                        (end_allowed ? "..=" : "..") + std::to_string(after);
            }
            issues.push_back({D::err_constant_index,
                              where(e.args[1]),
                              {index.str(), range},
                              std::string(sources.text(where(e.args[0])))});
            return {Form::Undefined};
        }
        return invalid(id, "pointer offset " + index.str() + " outside the object");
    }
    base.data.bits = off;
    if (subscript && !array && misaligned(base, types[p.expr(id).type].align))
        return invalid(id, "misaligned pointer subscript");
    return base;
}

Value Evaluator::address(ExprId id, bool end_allowed) {
    auto &h = p.expr(id);
    auto &e = tree.exprs[id];
    auto &t = types[h.type];
    if (h.op == Op::Variable) {
        auto &s = p.symbols[h.symbol];
        if (s.kind != SymbolKind::Global)
            return runtime(e.span, "address of a local binding");
        if (s.thread_local_storage)
            return runtime(e.span, "address of C thread-local object '" + s.name + "'");
        Value root{Form::Known, {Data::Symbol, h.type, 0, h.symbol}};
        if (t.size)
            root.bounds = Bounds{0, t.size};
        return root;
    }
    if (h.op == Op::Index) {
        auto base = h.arrow ? value(e.args[0]) : address(e.args[0], false);
        auto index = value(e.args[1]);
        return advance(id, std::move(base), index, t.size, false, end_allowed);
    }
    if (h.op == Op::Deref || h.op == Op::Field) {
        auto pointer = h.op == Op::Deref || h.arrow;
        auto base = pointer ? value(e.args[0]) : address(e.args[0], false);
        if (!base.known())
            return base;
        auto offset = base.data.bits;
        if (pointer) {
            auto &object = types[types[type(e.args[0])].element];
            if (misaligned(base, object.align))
                return invalid(id, "misaligned access to '" + object.name + "'");
            if ((!base.data.symbolic() && !offset) ||
                (base.bounds && (offset < base.bounds->begin || offset >= base.bounds->end ||
                                 object.size > base.bounds->end - offset)))
                return invalid(id, "invalid pointer access");
        }
        if (h.op == Op::Field) {
            auto &field = p.symbols[h.symbol];
            base.data.bits += field.bit_offset / 8;
            base.bounds = Bounds{base.data.bits, base.data.bits + t.size};
        }
        return base;
    }
    value(id);
    return runtime(e.span, "address of a temporary");
}

Value Evaluator::address_operation(ExprId id, Value left, Value right) {
    auto &e = tree.exprs[id];
    auto &op = e.op.text;
    auto result = p.expr(id).type;
    auto &a = left.data, &b = right.data;
    auto &ta = types[a.type], &tb = types[b.type];
    auto unresolved = [&] {
        return runtime(e.op.span, "the operation needs the final address bits");
    };

    if (types[result].pointer()) {
        if (tb.pointer())
            return advance(id, std::move(right), left, types[tb.element].size, false, true);
        return advance(id, std::move(left), right, types[ta.element].size, op == "-", true);
    }
    if (types[result].kind == Kind::Integer && !types[result].is_signed &&
        (op == "+" || op == "-")) {
        // The integer operation wraps at target width. Preserve the
        // relocation and bounds across a round trip through usize.
        if (a.symbolic() && !b.symbolic()) {
            a.bits += op == "+" ? b.bits : -b.bits;
            return left;
        }
        if (!a.symbolic() && b.symbolic() && op == "+") {
            b.bits += a.bits;
            return right;
        }
    }
    bool same =
        a.kind == b.kind && a.symbol == b.symbol && (a.kind != Data::String || a.bytes == b.bytes);
    if (op == "==" || op == "!=") {
        if (!same) {
            // Classification must not depend on the backend's choice of
            // literal storage. A cast to usize preserves both origins.
            if (a.kind == Data::String && b.kind == Data::String)
                return runtime(e.op.span, "comparison of addresses from different string literals");
            // The end of one object may coincide with the start of another.
            // An integer addend can also reach beyond the original symbol.
            auto may_meet = [&](const InitialData &x, const InitialData &y) {
                if (!x.symbolic())
                    return x.bits != 0;
                if (types[x.type].callable())
                    return false;
                auto size = x.kind == Data::String ? x.bytes.size() + 1
                                                   : types[p.symbols[x.symbol].type].size;
                return x.bits > size || (x.bits == size && y.symbolic() && !y.bits);
            };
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
            return v.bounds && v.data.bits >= v.bounds->begin && v.data.bits <= v.bounds->end;
        };
        if (result == bool_type && !ta.is_signed && inside(left) && inside(right))
            return Value::scalar(result, number(left).binary(op, number(right)).bits);
        return unresolved();
    }
    if (!same)
        return invalid(id, op == "-" ? "subtraction of unrelated pointers"
                                     : "ordering of unrelated pointers");
    if (op == "-") {
        if (left.bounds && right.bounds &&
            (left.bounds->begin != right.bounds->begin || left.bounds->end != right.bounds->end))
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

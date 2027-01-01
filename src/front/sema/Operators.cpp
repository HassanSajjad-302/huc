#include "front/sema/Checker.h"
#include <array>

namespace huc::front {
using syntax::Expr;

TypeId Checker::unary(ExprId id, TypeId expected) {
    auto &e = tree.exprs[id];
    auto &h = p.expr(id);
    auto arg = e.args.front();
    auto &op = e.op.text;
    if (negative_literal(id)) {
        auto n = syntax::parse_number(tree.exprs[arg].op.text);
        auto t = types.named(n.suffix);
        auto value = Integer(n.digits, n.base).negate();
        if (!value.fits(types[t].size * 8, true))
            d.report(D::err_literal_range, e.span, {value.str(), types[t].name});
        mark_exact(id, t, value.low_bits());
        return t;
    }
    auto t = expression(arg, op == "&" || op == "*" || op == "!" ? TypeId{} : expected);
    auto &v = p.expr(arg);
    auto &ty = types[t];
    if (t == error_type)
        return t;
    if (t == never_type) {
        if (op == "&")
            d.report(D::err_not_place, e.span, {"&"});
        h.op = Op::Unary;
        return t;
    }
    if (op == "&") {
        h.op = Op::Address;
        if (!v.place)
            d.report(D::err_not_place, e.span, {"&"});
        if (v.bit_field)
            d.report(D::err_bit_field_address, e.span, {text(arg)});
        return types.pointer(t, v.writable);
    }
    if (op == "*" && ty.pointer()) {
        h.op = Op::Deref;
        h.place = true;
        h.writable = ty.writable;
        h.exact = !types[ty.element].inheritable;
        return require_object(ty.element, e.span, "dereference", true) ? ty.element : error_type;
    }
    if (op == "take" || op == "copy") {
        h.op = op == "take" ? Op::Take : Op::LogicalCopy;
        if (op == "take" && !v.place)
            d.report(D::err_take_place, where(arg));
        if (t == void_type)
            d.report(D::err_void_value, where(arg), {text(arg)});
        h.type = t;
        check_move(id);
        return t;
    }
    h.op = Op::Unary;
    check_read(arg);
    if (op == "!" && ty.condition())
        return bool_type;
    if (ty.numeric() && (op == "+" || op == "-"))
        return t;
    if (ty.kind == Kind::Integer && op == "~")
        return t;
    d.report(D::err_operator, e.op.span, {op, ty.name});
    return error_type;
}

TypeId Checker::binary(ExprId id, TypeId expected) {
    auto &e = tree.exprs[id];
    auto &h = p.expr(id);
    auto lhs = e.args[0], rhs = e.args[1];
    auto &op = e.op.text;
    h.op = Op::Binary;
    if (e.short_circuit_binary()) {
        condition(lhs);
        condition(rhs);
        return bool_type;
    }
    const bool compare = e.comparison(), shift = e.shift();
    const bool equality = op == "==" || op == "!=";
    auto left_hint = hint(lhs), right_hint = hint(rhs);
    auto context = compare ? TypeId{} : expected;
    if (!context && !compare && !shift && !left_hint && !right_hint)
        context = default_type(e.args, UseDefault::Bind);
    std::optional<Integer> numbers[2];
    auto infer = [&](ExprId id, TypeId hint, TypeId other) {
        if (hint)
            return expression(id);
        if (compare && literal_only(id)) {
            auto &number = numbers[id == rhs] = compared(id, other);
            return number ? p.expr(id).type : error_type;
        }
        return expression(id, other && (compare || types[other].numeric()) ? other : context);
    };
    // The literal null has no type, and `~` takes that of the other operand.
    // So an operand beside them gets its default type first.
    auto open = [&](ExprId id) {
        auto &node = tree.exprs[id];
        return literal_only(id) || (node.kind == Expr::Literal && node.op.text == "null");
    };
    if (compare && !left_hint && !right_hint) {
        if (open(lhs) && !open(rhs))
            right_hint = expression(rhs);
        if (open(rhs) && !open(lhs))
            left_hint = expression(lhs);
    }
    auto l = shift ? expression(lhs, context) : infer(lhs, left_hint, right_hint);
    if (shift)
        check_shift(rhs, l);
    auto r = shift ? expression(rhs) : infer(rhs, right_hint, left_hint);
    auto &lt = types[l], &rt = types[r];
    if (l == error_type || r == error_type)
        return error_type;
    if (l == never_type || r == never_type)
        return never_type;
    check_read(lhs);
    check_read(rhs);
    auto outside = [](const std::optional<Integer> &number, const Type &other) {
        return number && other.kind == Kind::Integer &&
               !number->fits(other.size * 8, other.is_signed);
    };
    if (!l || !r || outside(numbers[0], rt) || outside(numbers[1], lt)) {
        // The number lies beyond every value of the other operand, so its
        // sign already decides.
        auto wide = l ? 1 : 0;
        if (auto other = l ? l : r; other && types[other].kind != Kind::Integer) {
            d.report(D::err_literal_range, where(e.args[wide]), {numbers[wide]->str(), "u64"});
            return error_type;
        }
        Integer other("0");
        h.constant = true;
        h.bits =
            holds(op, (numbers[0] ? *numbers[0] : other).compare(numbers[1] ? *numbers[1] : other));
        return bool_type;
    }
    if (lt.numeric() && rt.numeric()) {
        if (shift && lt.kind == Kind::Integer && rt.kind == Kind::Integer)
            return l;
        if (compare && lt.kind == Kind::Integer && rt.kind == Kind::Integer)
            return bool_type;
        auto common = types.common(l, r);
        if (common == error_type) {
            d.report(D::err_common_type, e.op.span, {lt.name, rt.name, op});
            return error_type;
        }
        if (lt.kind == Kind::Integer || compare || op == "+" || op == "-" || op == "*" ||
            op == "/") {
            check_divisor(id, r);
            convert(lhs, common);
            convert(rhs, common);
            return compare ? bool_type : common;
        }
    }
    if (lt.pointer() && (op == "+" || op == "-") && rt.kind == Kind::Integer) {
        require_object(lt.element, e.span, "pointer arithmetic", true);
        return l;
    }
    if (rt.pointer() && op == "+" && lt.kind == Kind::Integer) {
        require_object(rt.element, e.span, "pointer arithmetic", true);
        return r;
    }
    if (lt.pointer() && rt.pointer() && lt.element == rt.element && op == "-") {
        require_object(lt.element, e.span, "pointer subtraction", true);
        return isize_type;
    }
    if (compare && (lt.kind == Kind::Enum || rt.kind == Kind::Enum)) {
        if (l != r)
            d.report(D::err_type_mismatch, e.op.span, {rt.name, lt.name});
        return bool_type;
    }
    if (compare) {
        if (lt.pointer() && rt.pointer() && (equality || lt.element == rt.element) &&
            types.common(l, r) != error_type)
            return bool_type;
        if (equality && l == r && (lt.kind == Kind::Bool || lt.callable()))
            return bool_type;
        if (lt.callable() || rt.callable()) {
            d.report(D::err_function_comparison, e.op.span, {lt.name, rt.name, op});
            return error_type;
        }
    }
    d.report(D::err_operator, e.op.span, {op, lt.name + " and " + rt.name});
    return error_type;
}

TypeId Checker::conditional(ExprId id, TypeId expected) {
    auto &e = tree.exprs[id];
    auto &h = p.expr(id);
    condition(e.args[0]);
    auto left = e.args[1], right = e.args[2];
    requirements[left.index] = requirements[right.index] = requirements[id.index];
    auto a = hint(left), b = hint(right);
    auto target = a && a != never_type ? a : b && b != never_type ? b : expected;
    if (!target && !a && !b)
        target = default_type(std::array{left, right}, UseDefault::Bind);
    auto l = expression(left, target), r = expression(right, target);
    auto common = types.common(l, r);
    if (common == error_type) {
        d.report(D::err_common_type, e.op.span, {types[l].name, types[r].name, "?:"});
        return error_type;
    }
    for (auto child : {left, right}) {
        convert(child, common);
        consume(child);
    }
    h.op = Op::Conditional;
    return common;
}

TypeId Checker::assignment(ExprId id) {
    auto &e = tree.exprs[id];
    auto &h = p.expr(id);
    auto lhs = e.args[0], rhs = e.args[1];
    auto &left = tree.exprs[lhs];
    auto &right = tree.exprs[rhs];
    auto op = e.op.text;
    if (left.kind == Expr::Active) {
        h.op = Op::SetActive;
        auto target = left.args.front();
        h.symbol = lifetime_target(target, D::err_active_target);
        if (id != active_statement || op != "=" || left.op.text != "active" ||
            right.kind != Expr::Literal || right.literal != syntax::TokenKind::Keyword ||
            (right.op.text != "true" && right.op.text != "false") || right.parenthesized)
            d.report(D::err_active_form, e.span);
        h.bits = right.op.text == "true";
        return void_type;
    }
    auto t = expression(lhs);
    auto &dest = p.expr(lhs);
    bool delayed =
        dest.root && dest.op == Op::Variable && symbols[dest.root].attrs.noinit && op == "=";
    if (!dest.place)
        d.report(D::err_assignment_target, left.span, {text(lhs)});
    else if (!delayed)
        writable(lhs, "assignment");
    h.op = Op::Assign;
    h.root = dest.root;
    if (op == "=") {
        transfer(rhs, t);
    } else {
        const bool shift = op == "<<=" || op == ">>=";
        if (shift)
            check_shift(rhs, t);
        auto rhs_type = expression(rhs, types[t].numeric() && !shift ? t : TypeId{});
        if (t == error_type || rhs_type == error_type)
            return error_type;
        if (types[t].pointer() && (op == "+=" || op == "-=") &&
            types[rhs_type].kind == Kind::Integer) {
            require_object(types[t].element, e.span, "pointer arithmetic", true);
        } else if (!types[t].numeric() || (types[t].kind == Kind::Float && op != "+=" &&
                                           op != "-=" && op != "*=" && op != "/=")) {
            d.report(D::err_operator, e.op.span, {op, types[t].name});
        } else if (shift) {
            if (types[rhs_type].kind != Kind::Integer)
                d.report(D::err_operator, e.op.span,
                         {op, types[t].name + " and " + types[rhs_type].name});
        } else {
            convert(rhs, t);
            check_divisor(id, rhs_type);
        }
    }
    return types[t].advanced ? void_type : t;
}

TypeId Checker::intrinsic(ExprId id, TypeId) {
    auto &e = tree.exprs[id];
    auto &h = p.expr(id);
    auto target = type(e.target);
    if (target == error_type)
        return error_type;
    auto &t = types[target];
    auto op = e.op.text;
    if (op == "is_basic" || op == "is_copyable" || op == "is_relocatable" ||
        op == "is_default_initializable") {
        if (!e.args.empty()) {
            d.report(D::err_intrinsic_arguments, e.span,
                     {op, "no values", std::to_string(e.args.size())});
            return error_type;
        }
        prepare_record(target, e.span);
        if (options.language == syntax::Language::Huc1 && !t.complete && !t.foreign &&
            t.kind == Kind::Record && (op == "is_copyable" || op == "is_relocatable")) {
            bool copy = op == "is_copyable";
            bool answer = early_property(target, copy);
            early[target].push_back({e.span, copy, answer});
            h.op = Op::Value;
            h.constant = true;
            h.bits = answer;
            return bool_type;
        }
        if (!t.object() || !t.complete) {
            d.report(D::err_type_query, e.span, {op, t.name});
            return error_type;
        }
        h.op = Op::Value;
        h.constant = true;
        if (op == "is_basic")
            h.bits = !t.advanced;
        else if (op == "is_copyable")
            h.bits = t.copyable && !t.abstract;
        else if (op == "is_relocatable")
            h.bits = t.relocatable;
        else {
            auto base = target;
            while (types[base].kind == Kind::Array)
                base = types[base].element;
            auto &elem = types[base];
            h.bits = elem.abstract             ? false
                     : elem.kind == Kind::Enum ? elem.enumerators.contains(0)
                                               : elem.kind != Kind::Record || elem.foreign ||
                                                     elem.is_union || p.default_init(base);
        }
        return bool_type;
    }
    bool layout_query = op == "size_of" || op == "align_of" || op == "offset_of";
    if (e.args.size() != (layout_query ? 0u : 1u)) {
        d.report(D::err_intrinsic_arguments, e.span,
                 {op, layout_query ? "no values" : "one value", std::to_string(e.args.size())});
        return error_type;
    }
    if (layout_query) {
        h.op = Op::Layout;
        if (op == "offset_of") {
            if (t.kind != Kind::Record) {
                d.report(D::err_object_type, tree.types[e.target].span,
                         {t.name, "an offset_of record"});
                return error_type;
            }
            resolve_offset(id, target);
            return usize_type;
        }
        if (!t.object()) {
            d.report(D::err_layout_query, e.span, {op});
            return error_type;
        }
        if (!require_object(target, e.span, op, true))
            return error_type;
        h.bits = op == "size_of" ? t.size : t.align;
        h.constant = true;
        return usize_type;
    }
    auto arg = e.args[0];
    auto old = pointer_cast;
    if (op == "ptr_as")
        pointer_cast = arg;
    auto from = expression(arg, op == "as" && (t.callable() || t.pointer()) ? target : TypeId{});
    pointer_cast = old;
    auto &s = types[from];
    h.op = Op::Cast;
    if (from == error_type)
        return error_type;
    if (op == "bit_as") {
        h.op = Op::BitCast;
        check_read(arg);
        if (!types.bit_castable(from))
            d.report(D::err_object_type, where(arg), {s.name, "a bit_as source"});
        else if (!types.bit_castable(target))
            d.report(D::err_object_type, tree.types[e.target].span, {t.name, "a bit_as target"});
        else if (s.size != t.size)
            d.report(D::err_bit_as_size, e.span,
                     {s.name, std::to_string(s.size), t.name, std::to_string(t.size)});
    } else if (op == "enum_as") {
        check_read(arg);
        if (t.kind != Kind::Enum)
            d.report(D::err_cast, e.span, {s.name, t.name});
        else if (from != t.element)
            d.report(D::err_type_mismatch, where(arg), {s.name, types[t.element].name});
        else {
            auto operand = arg;
            if (tree.exprs[operand].kind == Expr::Old)
                operand = tree.exprs[operand].args[0];
            auto &node = tree.exprs[operand];
            if (literal_only(operand) || node.kind == Expr::Literal ||
                (node.kind == Expr::Unary && node.op.text == "-" &&
                 tree.exprs[node.args.front()].kind == Expr::Literal)) {
                auto n = literal_value(operand);
                if (n && !t.enumerators.contains(n->low_bits() & t.mask()))
                    d.report(D::err_enum_member, where(operand), {n->str(), t.name})
                        .note(D::note_declaration, symbols[t.declaration].span, {t.name});
            }
        }
    } else if (op == "ptr_as") {
        bool valid =
            (s.pointer() && (t.pointer() || target == usize_type)) ||
            (s.callable() && !s.slot() && ((t.callable() && !t.slot()) || target == usize_type)) ||
            (from == usize_type && (t.pointer() || (t.callable() && !t.slot())));
        if (!valid)
            d.report(D::err_pointer_cast, e.span, {s.name, t.name});
    } else if (s.kind == Kind::Enum && s.element == target) {
        check_read(arg);
    } else if (t.kind == Kind::Enum) {
        d.report(D::err_cast, e.span, {s.name, t.name})
            .explain("use enum_as<" + t.name + "> with a named value of type " +
                     types[t.element].name);
    } else if (s.kind == Kind::Record && t.kind == Kind::Record) {
        h.op = Op::Slice;
        if (!types.derived(from, target) || from == target) {
            d.report(D::err_invalid_slice, e.span,
                     {t.name, s.name, "the destination is not a base"});
            return error_type;
        }
        if (!require_object(from, e.span, "base conversion"))
            return error_type;
        auto &operand = p.expr(arg);
        std::string reason;
        if (t.abstract)
            reason = "the base is abstract";
        else if (!s.relocatable)
            reason = "the source cannot be relocated";
        else if (s.advanced && operand.place && !operand.writable)
            reason = "the source is fixed";
        if (!reason.empty())
            d.report(D::err_invalid_slice, e.span, {t.name, s.name, reason})
                .note(D::note_declaration, symbols[s.declaration].span, {s.name});
        else
            consume(arg);
    } else if (!((s.numeric() && t.numeric()) ||
                 ((t.pointer() || t.callable()) && types.rank(from, target) >= 0))) {
        d.report(D::err_cast, e.span, {s.name, t.name});
    }
    return target;
}
} // namespace huc::front

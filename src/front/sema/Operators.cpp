#include "front/sema/Checker.h"

namespace huc::front {
using syntax::Expr;

TypeId Checker::unary(ExprId id, TypeId expected) {
    auto &e = tree.exprs[id];
    auto &h = p.expr(id);
    auto arg = e.args.front();
    auto &op = e.op.text;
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
        require_object(ty.element, e.span, "dereference", true);
        return ty.element;
    }
    if (op == "take" || op == "copy") {
        h.op = op == "take" ? Op::Take : Op::LogicalCopy;
        if (op == "take" && !v.place)
            d.report(D::err_take_place, where(arg));
        if (t == void_type)
            d.report(D::err_void_value, where(arg), {text(arg)});
        h.type = t;
        if (!ty.complete)
            pending.push_back([this, id] { check_move(id); });
        else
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
    if (op == "&&" || op == "||") {
        condition(lhs);
        condition(rhs);
        return bool_type;
    }
    int order = syntax::precedence(op);
    bool compare = order == 8 || order == 9;
    bool shift = order == 10;
    auto left_hint = hint(lhs), right_hint = hint(rhs);
    auto context = compare ? TypeId{} : expected;
    auto infer = [&](ExprId id, TypeId hint, TypeId other) {
        if (hint)
            return expression(id);
        if (other && types[other].numeric()) {
            if (compare && types[other].kind == Kind::Integer) {
                if (auto v = exact(id);
                    v && !v->fits(types[other].size * 8, types[other].is_signed))
                    return expression(id);
            }
            return expression(id, other);
        }
        return expression(id, other && compare ? other : context);
    };
    // The literal null has no type. A name beside it takes the default
    // slot type first, which then supplies the type of the null.
    auto is_null = [&](ExprId id) {
        auto &node = tree.exprs[id];
        return node.kind == Expr::Literal && node.op.text == "null";
    };
    if (compare && !left_hint && !right_hint) {
        if (is_null(lhs) && !is_null(rhs))
            right_hint = expression(rhs);
        if (is_null(rhs) && !is_null(lhs))
            left_hint = expression(lhs);
    }
    auto l = shift ? expression(lhs, context) : infer(lhs, left_hint, right_hint);
    auto r = shift ? expression(rhs) : infer(rhs, right_hint, left_hint);
    auto &lt = types[l], &rt = types[r];
    if (l == error_type || r == error_type)
        return error_type;
    if (l == never_type || r == never_type)
        return never_type;
    check_read(lhs);
    check_read(rhs);
    if (lt.numeric() && rt.numeric()) {
        if (shift && lt.kind == Kind::Integer && rt.kind == Kind::Integer) {
            if (auto k = exact(rhs); k && (!k->fits(32, false) || k->low_bits() >= 8 * lt.size))
                d.report(D::err_literal_shift, where(rhs), {k->str(), lt.name});
            return l;
        }
        if (compare && lt.kind == Kind::Integer && rt.kind == Kind::Integer)
            return bool_type;
        auto common = types.common(l, r);
        if (common == error_type) {
            d.report(D::err_common_type, e.op.span, {lt.name, rt.name, op});
            return error_type;
        }
        if (lt.kind == Kind::Integer || compare || op == "+" || op == "-" || op == "*" ||
            op == "/") {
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
        return builtin(Builtin::ISize);
    }
    if (compare && (lt.kind == Kind::Enum || rt.kind == Kind::Enum)) {
        if (l != r)
            d.report(D::err_type_mismatch, e.op.span, {rt.name, lt.name});
        return bool_type;
    }
    if (compare) {
        if (lt.pointer() && rt.pointer() && (order == 8 || lt.element == rt.element) &&
            types.common(l, r) != error_type)
            return bool_type;
        if (order == 8 && l == r && (lt.kind == Kind::Bool || lt.callable()))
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
    auto l = expression(left, target), r = expression(right, target);
    auto common = types.common(l, r);
    if (common == error_type && l != error_type && r != error_type)
        d.report(D::err_common_type, e.op.span, {types[l].name, types[r].name, "?:"});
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
        expression(target);
        auto root = p.expr(target).root;
        h.symbol = root;
        if (!root || tree.exprs[target].kind != Expr::Symbol || !symbols[root].mut)
            d.report(D::err_active_target, left.span);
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
    if (!dest.place && t != error_type)
        d.report(D::err_assignment_target, left.span, {text(lhs)});
    else if (!delayed)
        writable(lhs, "assignment");
    h.op = Op::Assign;
    h.root = dest.root;
    if (op == "=") {
        transfer(rhs, t);
    } else {
        auto rhs_type = expression(rhs, types[t].numeric() ? t : TypeId{});
        if (types[t].pointer() && (op == "+=" || op == "-=") &&
            types[rhs_type].kind == Kind::Integer) {
            require_object(types[t].element, e.span, "pointer arithmetic", true);
        } else if (!types[t].numeric() || (types[t].kind == Kind::Float && op != "+=" &&
                                           op != "-=" && op != "*=" && op != "/=")) {
            d.report(D::err_operator, e.op.span, {op, types[t].name});
        } else if (op == "<<=" || op == ">>=") {
            if (types[rhs_type].kind != Kind::Integer && rhs_type != error_type)
                d.report(D::err_operator, e.op.span,
                         {op, types[t].name + " and " + types[rhs_type].name});
            if (auto k = exact(rhs);
                k && (!k->fits(32, false) || k->low_bits() >= 8 * types[t].size))
                d.report(D::err_literal_shift, where(rhs), {k->str(), types[t].name});
        } else
            convert(rhs, t);
    }
    return types[t].advanced ? void_type : t;
}

// An opaque record may declare a destructor or contain an Advanced
// field later. In that case its assignment never produces a temporary.
// Propagate the completed result through any enclosing conditional
// expressions before MIR decides which temporaries need cleanup.
void Checker::finish_assignments() {
    std::set<ExprId> became_void;
    for (uint32_t n = 0; n < p.exprs.size(); ++n) {
        ExprId id{n};
        auto &h = p.expr(id);
        if (h.op == Op::Conditional) {
            auto &args = tree.exprs[id].args;
            auto a = args[1], b = args[2];
            if (!became_void.contains(a) && !became_void.contains(b))
                continue;
            auto no_value = [&](ExprId arm) {
                return type_of(arm) == void_type || type_of(arm) == never_type;
            };
            if (!no_value(a) || !no_value(b))
                continue;
            became_void.erase(a);
            became_void.erase(b);
        } else if (h.op != Op::Assign || !types[h.type].advanced)
            continue;
        h.type = void_type;
        h.convert_to = {};
        if (h.transfer != Transfer::Discard)
            became_void.insert(id);
    }
    for (auto id : became_void)
        d.report(D::err_void_value, where(id), {text(id)});
}

TypeId Checker::intrinsic(ExprId id, TypeId) {
    auto &e = tree.exprs[id];
    auto &h = p.expr(id);
    auto target = type(e.target);
    auto &t = types[target];
    auto op = e.op.text;
    bool layout_query = op == "size_of" || op == "align_of" || op == "offset_of";
    if (e.args.size() != (layout_query ? 0u : 1u)) {
        d.report(D::err_intrinsic_arguments, e.span,
                 {op, layout_query ? "no values" : "one value", std::to_string(e.args.size())});
        return error_type;
    }
    if (layout_query) {
        h.op = Op::Layout;
        h.constant = true;
        if (target == error_type)
            return error_type;
        if (op == "offset_of") {
            if (t.kind != Kind::Record) {
                d.report(D::err_object_type, tree.types[e.target].span,
                         {t.name, "an offset_of record"});
                return error_type;
            }
            auto query = [this, id, target, view = boundary] { resolve_offset(id, target, view); };
            if (t.foreign || t.complete)
                query();
            else
                pending.push_back(query);
            return usize_type;
        }
        if (!t.object()) {
            d.report(D::err_layout_query, e.span, {op});
            return error_type;
        }
        require_object(target, e.span, op, true);
        auto resolve = [this, target, id, op] {
            auto &type = types[target];
            p.expr(id).bits = op == "size_of" ? type.size : type.align;
        };
        if (t.complete)
            resolve();
        else
            pending.push_back(resolve);
        return usize_type;
    }
    auto arg = e.args[0];
    auto old = pointer_cast;
    if (op == "ptr_as")
        pointer_cast = arg;
    auto before = d.error_count();
    auto from = expression(arg, op == "as" && (t.callable() || t.pointer()) ? target : TypeId{});
    pointer_cast = old;
    auto &s = types[from];
    h.op = Op::Cast;
    if (from == error_type || target == error_type || d.error_count() != before)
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
            if (node.kind == Expr::Literal ||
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
        auto check = [this, id, arg, from, target] {
            auto &base = types[target], &source = types[from];
            auto &operand = p.expr(arg);
            std::string reason;
            if (base.abstract)
                reason = "the base is abstract";
            else if (!source.relocatable)
                reason = "the source cannot be relocated";
            else if (source.advanced && operand.place && !operand.writable)
                reason = "the source is fixed";
            if (!reason.empty())
                d.report(D::err_invalid_slice, where(id), {base.name, source.name, reason})
                    .note(D::note_declaration, symbols[source.declaration].span, {source.name});
            else
                consume(arg);
        };
        require_object(from, e.span, "base conversion");
        if (s.complete)
            check();
        else
            pending.push_back(check);
    } else if (!((s.numeric() && t.numeric()) ||
                 ((t.pointer() || t.callable()) && types.rank(from, target) >= 0))) {
        d.report(D::err_cast, e.span, {s.name, t.name});
    }
    return target;
}
} // namespace huc::front

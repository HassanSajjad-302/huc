#include "front/sema/Checker.h"
#include <algorithm>

namespace huc::front {
using syntax::Expr;
using syntax::TokenKind;
namespace {
constexpr TypeId defaults[] = {i32_type, builtin(Builtin::I64), builtin(Builtin::U64)};

bool fits(const Integer &value, const Type &t) {
    return value.fits(t.size * 8, t.is_signed);
}
} // namespace

// Whether only unsuffixed integer literals and C constants make up this
// expression. It is then one exact number. Every level of a long sum asks
// again, so keep the answer.
bool Checker::literal_only(ExprId id) {
    auto &known = literals[id.index];
    if (d.stopped())
        return false;
    if (known == Literal::Unasked)
        known = find_literals(id);
    return known != Literal::No;
}

// No type can change a shift count or a divisor without `~`, so report their
// errors right here.
Checker::Literal Checker::find_literals(ExprId id) {
    auto &e = tree.exprs[id];
    auto &op = e.op.text;
    if (e.kind == Expr::Literal)
        return e.literal == TokenKind::Integer && syntax::parse_number(op).suffix.empty()
                   ? Literal::Exact
                   : Literal::No;
    if (e.kind == Expr::Symbol && e.path.parts.size() == 2 && e.path.parts[0].text == "c") {
        auto sym = resolve_name(id).symbol;
        if (!sym || symbols[sym].kind != SymbolKind::Constant)
            return Literal::No;
        p.expr(id).symbol = sym;
        return Literal::Exact;
    }
    // Saving a number early does not split an exact expression.
    if (e.kind == Expr::Old)
        return literal_only(e.args[0]) ? literals[e.args[0].index] : Literal::No;
    if (e.kind == Expr::Unary) {
        if ((op != "+" && op != "-" && op != "~") || !literal_only(e.args[0]))
            return Literal::No;
        return op == "~" ? Literal::Contextual : literals[e.args[0].index];
    }
    if (!e.arithmetic() || !literal_only(e.args[0]) || !literal_only(e.args[1]))
        return Literal::No;
    auto left = literals[e.args[0].index];
    auto right = e.args[1];
    if (e.shift()) {
        check_shift(right, {});
        return d.stopped() ? Literal::No : left;
    }
    if (literals[right.index] == Literal::Contextual)
        return Literal::Contextual;
    check_divisor(id, {});
    return d.stopped() ? Literal::No : left;
}

// The value of a literal-only expression in this type, or why it has none.
// Without an integer type `~v` is -v - 1, as in every signed type.
std::optional<Integer> Checker::exact(ExprId id, TypeId context, Failure *why) {
    auto &e = tree.exprs[id];
    auto &op = e.op.text;
    auto fail = [&](Failure failure) -> std::optional<Integer> {
        if (why)
            *why = std::move(failure);
        return {};
    };
    if (e.kind == Expr::Literal) {
        auto n = syntax::parse_number(op);
        return Integer(n.digits, n.base);
    }
    if (e.kind == Expr::Symbol) {
        auto &s = symbols[p.expr(id).symbol];
        return Integer::from_bits(s.value, 64, types[s.type].is_signed);
    }
    auto left = exact(e.args[0], context, why);
    if (!left || e.kind == Expr::Old)
        return left;
    if (e.kind == Expr::Unary) {
        if (op != "~")
            return op == "-" ? left->negate() : *left;
        auto &t = types[context];
        const bool limited = t.kind == Kind::Integer && !t.is_signed;
        if (limited && !fits(*left, t))
            return fail({D::err_literal_range, where(e.args[0]), {left->str(), t.name}});
        return left->apply("^",
                           Integer::from_bits(UINT64_MAX, limited ? t.size * 8 : 64, !limited));
    }
    // check_shift has already validated and bound the independent count.
    if (e.shift())
        return left->shift(op, p.expr(e.args[1]).bits);
    auto right = exact(e.args[1], context, why);
    if (!right)
        return {};
    if ((op == "/" || op == "%") && right->is_zero())
        return fail({D::err_literal_division, where(e.args[1]), {op}});
    return left->apply(op, *right);
}

std::optional<Integer> Checker::checked_number(ExprId id, TypeId context) {
    Failure why;
    auto value = exact(id, context, &why);
    if (!value)
        d.report(why.code, why.site, std::move(why.values));
    return value;
}

// A C constant alone keeps its C type.
TypeId Checker::default_type(ExprId id, const Integer &value) const {
    if (tree.exprs[id].kind == Expr::Old)
        id = tree.exprs[id].args.front();
    if (tree.exprs[id].kind == Expr::Symbol)
        return symbols[p.expr(id).symbol].type;
    for (auto t : defaults)
        if (fits(value, types[t]))
            return t;
    return {};
}

// Arms of `?:`, elements of an array and most operands share one type. If
// only literals decide it, take the first default that holds all of them.
TypeId Checker::default_type(std::span<const ExprId> shared, UseDefault use) {
    TypeId common;
    bool uniform = true;
    std::vector<std::pair<ExprId, Integer>> values;
    auto add = [&](auto &add, ExprId id) -> bool {
        auto &e = tree.exprs[id];
        TypeId type;
        if (literal_only(id)) {
            auto value = exact(id);
            if (value)
                type = default_type(id, *value);
            if (!type)
                return false;
            values.emplace_back(id, std::move(*value));
        } else if (e.kind == Expr::Literal && e.literal == TokenKind::Float)
            type = builtin(Builtin::F64);
        else if (e.kind == Expr::Conditional)
            return add(add, e.args[1]) && add(add, e.args[2]);
        else if (e.arithmetic() && !e.shift())
            return add(add, e.args[0]) && add(add, e.args[1]);
        else if (e.kind == Expr::Unary || e.kind == Expr::Old || e.shift())
            return add(add, e.args[0]);
        else
            return false;
        if (common && types[common].kind != types[type].kind)
            return false;
        uniform &= !common || common == type;
        common = type;
        return true;
    };
    for (auto id : shared)
        if (!add(add, id))
            return {};
    if (!uniform) {
        common = {};
        for (auto t : defaults)
            if (std::ranges::all_of(values, [&](auto &v) { return fits(v.second, types[t]); })) {
                common = t;
                break;
            }
    }
    // Inferring u64 must not give an already evaluated ~ a new width.
    // Ranking is speculative: only commit numbers for a real use.
    if (common && use == UseDefault::Bind)
        for (const auto &[id, value] : values)
            mark_exact(id, common, value.low_bits());
    return common;
}

// Only the whole expression has a value. Tools can ask for the type of
// each part, and a shift count has its own.
void Checker::mark_exact(ExprId id, TypeId t, uint64_t bits) {
    auto &h = p.expr(id);
    h.op = Op::Value;
    h.type = t;
    h.bits = bits;
    h.constant = h.checked = true;
    auto &e = tree.exprs[id];
    if (!e.args.empty())
        mark_exact(e.args[0], t, 0);
    if (e.args.size() > 1 && !e.shift())
        mark_exact(e.args[1], t, 0);
}

TypeId Checker::number(ExprId id, TypeId expected) {
    auto context = types[expected].kind == Kind::Integer ? expected : TypeId{};
    auto value = checked_number(id, context);
    if (!value)
        return error_type;
    auto t = context ? context : default_type(id, *value);
    if (t && fits(*value, types[t])) {
        mark_exact(id, t, value->low_bits());
        return t;
    }
    auto &e = tree.exprs[id];
    std::string hint;
    if (context && context != char_type && e.shift()) {
        // A typed left operand such as 1i32 or ~0u8 shifts bits out instead.
        auto *left = &tree.exprs[e.args[0]];
        const bool flipped = left->kind == Expr::Unary && left->op.text == "~";
        if (flipped)
            left = &tree.exprs[left->args[0]];
        auto count = p.expr(e.args[1]).bits;
        if (left->kind == Expr::Literal && count < types[t].size * 8) {
            if (auto operand = exact(e.args[0], t); operand && fits(*operand, types[t]))
                hint = std::string("write ") + (flipped ? "~" : "") + left->op.text +
                       types[t].name + " " + e.op.text + " " + std::to_string(count) +
                       " to keep only the low " + std::to_string(types[t].size * 8) + " bits";
        }
    }
    auto &failure =
        type_error(D::err_literal_range, id, expected, {value->str(), t ? types[t].name : "u64"});
    if (!hint.empty())
        failure.explain(std::move(hint));
    return error_type;
}

// A comparison uses the exact number. It needs no type that holds it.
std::optional<Integer> Checker::compared(ExprId id, TypeId other) {
    auto context = types[other].kind == Kind::Integer ? other : TypeId{};
    auto value = checked_number(id, context);
    if (!value)
        return {};
    if (context && fits(*value, types[context]))
        mark_exact(id, context, value->low_bits());
    else
        mark_exact(id, default_type(id, *value), value->low_bits());
    return value;
}

void Checker::check_shift(ExprId id, TypeId left) {
    auto &t = types[left];
    if ((left && t.kind != Kind::Integer) || !literal_only(id))
        return;
    auto width = left ? t.size * 8 : Integer::max_shift + 1;
    auto report = [&](std::string amount) {
        d.report(D::err_literal_shift, where(id),
                 {std::move(amount), std::to_string(width - 1),
                  left ? "'" + t.name + "'" : "integer literals"});
    };
    // Ranking can revisit a count once the left operand has a type.
    auto &h = p.expr(id);
    if (h.checked) {
        if (h.bits >= width)
            report(std::to_string(h.bits));
        return;
    }
    auto count = checked_number(id);
    if (!count)
        return;
    if (!count->fits(32, false) || count->low_bits() >= width)
        return report(count->str());
    mark_exact(id, default_type(id, *count), count->low_bits());
}

// Whether a literal-only divisor is zero in this type. Only `~` makes a
// difference between two types.
bool Checker::zero_divisor(ExprId id, TypeId context) {
    auto &e = tree.exprs[id];
    if ((!e.op.text.starts_with('/') && !e.op.text.starts_with('%')) || !literal_only(e.args[1]))
        return false;
    // A shared default can be unsigned even though ~ was evaluated without
    // a context. Once bound, check the value that will actually be used.
    auto right = e.args[1];
    if (p.expr(right).op == Op::Old)
        right = tree.exprs[right].args.front();
    if (auto &rhs = p.expr(right); rhs.constant)
        return rhs.bits == 0;
    auto divisor = exact(right, context);
    return divisor && divisor->is_zero();
}

void Checker::check_divisor(ExprId id, TypeId context) {
    auto &e = tree.exprs[id];
    if (zero_divisor(id, context))
        d.report(D::err_literal_division, where(e.args[1]), {e.op.text});
}

// Why a candidate cannot take this number, if the source does not show it.
std::string Checker::misfit(ExprId id, TypeId t) {
    auto &e = tree.exprs[id];
    if (e.kind == Expr::Old)
        return misfit(e.args[0], t);
    if (e.kind == Expr::Literal || types[t].kind != Kind::Integer || !literal_only(id))
        return {};
    Failure why;
    if (auto value = exact(id, t, &why))
        return " because its value is " + value->str();
    if (why.code == D::err_literal_division)
        return " because a divisor is zero in that type";
    return " because '~' cannot take " + why.values[0] + " in that type";
}

// The minus belongs to a signed literal behind it, as in `-128i8`.
bool Checker::negative_literal(ExprId id) const {
    auto &e = tree.exprs[id];
    if (e.kind != Expr::Unary || e.op.text != "-")
        return false;
    auto &operand = tree.exprs[e.args[0]];
    return operand.kind == Expr::Literal && operand.literal == TokenKind::Integer &&
           syntax::parse_number(operand.op.text).suffix.starts_with('i');
}

// An empty hint means the surrounding context may still choose the type.
// Typed subexpressions are checked once, independent of destination type.
TypeId Checker::hint(ExprId id) {
    if (d.stopped())
        return {};
    auto &h = p.expr(id);
    if (h.checked)
        return h.type;
    auto &e = tree.exprs[id];
    if (literal_only(id) || d.stopped())
        return {};
    // Do not commit a virtual name to a slot before checking its other
    // operand, destination or the candidates of an overloaded initializer.
    if (e.kind == Expr::Symbol && e.path.parts.size() > 1 && e.path.parts.front().text != "c") {
        auto sym = resolve_name(id).symbol;
        if (sym && symbols[sym].slot >= 0)
            return {};
    }
    if (e.kind == Expr::Literal) {
        if (e.op.text == "null")
            return {};
        if ((e.literal == TokenKind::Integer || e.literal == TokenKind::Float) &&
            syntax::parse_number(e.op.text).suffix.empty())
            return {};
    }
    if (e.kind == Expr::Old)
        return hint(e.args[0]);
    if (e.kind == Expr::Unary && !negative_literal(id) &&
        (e.op.text == "-" || e.op.text == "+" || e.op.text == "~"))
        return hint(e.args[0]);
    if (e.arithmetic()) {
        auto lhs = hint(e.args[0]);
        if (e.shift()) {
            if (lhs)
                return expression(id);
            // A candidate can supply the left operand's width, never the
            // count's context. Diagnose errors in the count before ranking.
            auto count = e.args[1];
            if (literal_only(count))
                check_shift(count, {});
            else
                expression(count);
            return {};
        }
        auto rhs = hint(e.args[1]);
        // No parameter can change a zero divisor without `~`.
        const bool zero = literals[e.args[1].index] == Literal::Exact && zero_divisor(id, {});
        if (!lhs && !rhs && !zero)
            return {};
    }
    if (e.kind == Expr::Conditional) {
        condition(e.args[0]);
        auto a = hint(e.args[1]), b = hint(e.args[2]);
        if (!a && !b)
            return {};
    }
    if (e.kind == Expr::Array) {
        for (auto element : e.args)
            hint(element);
        return {};
    }
    return expression(id);
}

TypeId Checker::literal(ExprId id, TypeId expected) {
    auto &e = tree.exprs[id];
    auto &h = p.expr(id);
    h.op = Op::Value;
    h.constant = true;
    auto &s = e.op.text;
    if (e.literal == TokenKind::String) {
        h.op = Op::String;
        h.bytes = s;
        return types.pointer(char_type, false);
    }
    if (e.literal == TokenKind::Character) {
        h.bits = s.empty() ? 0 : static_cast<unsigned char>(s.front());
        return char_type;
    }
    if (s == "null")
        return types[expected].condition() && expected != bool_type ? expected : null_type;
    if (s == "true" || s == "false") {
        h.bits = s == "true";
        return bool_type;
    }
    auto n = syntax::parse_number(s);
    auto t = n.suffix.empty() ? TypeId{} : types.named(n.suffix);
    if (n.floating) {
        if (!t)
            t = types[expected].kind == Kind::Float ? expected : builtin(Builtin::F64);
        if (auto v = float_literal(n.digits, types[t].size == 4))
            h.bits = *v;
        else
            type_error(D::err_literal_range, id, t == expected ? expected : TypeId{},
                       {s, types[t].name});
    } else {
        Integer v(n.digits, n.base);
        if (!fits(v, types[t]))
            d.report(D::err_literal_range, e.span, {s, types[t].name});
        h.bits = v.low_bits();
    }
    return t;
}

// Calculate the default type without binding contextual operands. For
// [1u8, 2] the typed first element fixes the entire default to u8[2].
// Ranking each integer independently would spuriously tie it with i32[2].
TypeId Checker::array_hint(ExprId id) {
    TypeId element;
    auto &elements = tree.exprs[id].args;
    for (auto child : elements) {
        auto next = tree.exprs[child].kind == Expr::Array ? array_hint(child) : hint(child);
        if (!next || next == null_type || next == never_type || next == element)
            continue;
        if (!element)
            element = next;
        else if (types[element].numeric() && types[next].numeric())
            element = types.common(element, next);
        else
            element = error_type;
    }
    if (!element)
        element = default_type(elements, UseDefault::Rank);
    if (!element || element == error_type)
        return {};
    return types.array(element, elements.size());
}

int Checker::argument_rank(ExprId id, TypeId expected) {
    if (d.stopped())
        return -1;
    auto &e = tree.exprs[id];
    auto &t = types[expected];
    if (e.kind == Expr::Old)
        return argument_rank(e.args[0], expected);
    // The same number can suit several types. Its default is the best one.
    if (literal_only(id)) {
        auto value = exact(id, expected);
        if (!value || t.kind != Kind::Integer || !fits(*value, t))
            return -1;
        if (literals[id.index] == Literal::Contextual)
            value = exact(id);
        return value && default_type(id, *value) == expected ? 0 : 1;
    }
    if (e.kind == Expr::Literal && e.op.text == "null")
        return t.pointer() || t.callable() ? 0 : -1;
    if (e.kind == Expr::Array) {
        if (t.kind != Kind::Array || e.args.size() != t.count)
            return -1;
        int rank = 0;
        for (auto arg : e.args) {
            int score = argument_rank(arg, t.element);
            if (score < 0)
                return -1;
            rank = std::max(rank, score);
        }
        return array_hint(id) == expected ? 0 : rank;
    }
    if (e.kind == Expr::Symbol && e.path.parts.size() > 1) {
        auto [sym, qualifier] = resolve_name(id);
        if (sym && symbols[sym].slot >= 0) {
            // Reject unrelated overloads without binding the name to its
            // default slot. The winning parameter still gets to choose.
            if (!t.callable() || (!t.slot() && symbols[sym].attrs.abstract))
                return -1;
            return method_type(sym, qualifier, t.slot()) == expected ? 0 : -1;
        }
    }
    auto inferred = hint(id);
    if (!inferred) {
        if (e.kind == Expr::Literal && e.literal == TokenKind::Float) {
            if (t.kind != Kind::Float ||
                !float_literal(syntax::parse_number(e.op.text).digits, t.size == 4))
                return -1;
            return t.size == 8 ? 0 : 1;
        }
        if (e.kind == Expr::Unary)
            return argument_rank(e.args[0], expected);
        if (e.kind == Expr::Binary || e.kind == Expr::Conditional) {
            const auto left = e.args[e.kind == Expr::Binary ? 0 : 1], right = e.args.back();
            auto l = argument_rank(left, expected);
            if (l < 0)
                return -1;
            if (e.shift()) {
                if (literal_only(right) && p.expr(right).bits >= t.size * 8)
                    return -1;
                return l;
            }
            auto r = argument_rank(right, expected);
            if (r < 0 || zero_divisor(id, expected))
                return -1;
            return default_type(std::span(&id, 1), UseDefault::Rank) == expected ? 0
                                                                                 : std::max(l, r);
        }
        inferred = expression(id);
    }
    return types.rank(inferred, expected);
}
} // namespace huc::front

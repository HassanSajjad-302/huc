#include "front/sema/Checker.h"

namespace huc::front {
using syntax::Expr;
using syntax::TokenKind;
namespace {
TypeId natural(const Integer &value) {
    if (value.fits(32, true))
        return i32_type;
    if (value.fits(64, true))
        return builtin(Builtin::I64);
    return builtin(Builtin::U64);
}
} // namespace

std::optional<Integer> Checker::exact(ExprId id) {
    if (d.stopped())
        return {};
    auto [entry, added] = integers.try_emplace(id);
    if (!added)
        return entry->second;
    Depth depth(*this);
    if (nesting > 350) {
        d.report(D::err_nesting_limit, where(id), {"numeric expression", "350"});
        return {};
    }
    auto &e = tree.exprs[id];
    auto &op = e.op.text;
    auto &out = entry->second;
    if (e.kind == Expr::Literal && e.literal == TokenKind::Integer) {
        auto n = syntax::parse_number(op);
        if (n.suffix.empty())
            out.emplace(n.digits, n.base);
    } else if (e.kind == Expr::Symbol && e.path.parts.size() == 2 && e.path.parts[0].text == "c") {
        auto sym = resolve_name(id).symbol;
        if (sym && symbols[sym].kind == SymbolKind::Constant) {
            auto &s = symbols[sym];
            p.expr(id).symbol = sym;
            if (types[s.type].is_signed)
                out.emplace(std::to_string(static_cast<int64_t>(s.value)));
            else
                out.emplace(std::to_string(s.value));
        }
    } else if (e.kind == Expr::Unary && (op == "+" || op == "-")) {
        if (auto v = exact(e.args[0]))
            out = op == "-" ? v->negate() : *v;
    } else if (e.kind == Expr::Binary &&
               (op == "+" || op == "-" || op == "*" || op == "/" || op == "%")) {
        auto l = exact(e.args[0]), r = exact(e.args[1]);
        if (l && r) {
            if ((op == "/" || op == "%") && r->is_zero())
                d.report(D::err_literal_division, e.op.span);
            else
                out = l->apply(op, *r);
        }
    }
    return out;
}

void Checker::mark_exact(ExprId e, TypeId t) {
    auto &h = p.expr(e);
    h.op = Op::Value;
    h.type = t;
    h.constant = true;
    h.checked = true;
    h.bits = integers.at(e)->low_bits();
    for (auto child : tree.exprs[e].args)
        mark_exact(child, t);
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
    if (exact(id))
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
    if (e.kind == Expr::Unary && (e.op.text == "-" || e.op.text == "+" || e.op.text == "~"))
        return hint(e.args[0]);
    if (e.kind == Expr::Binary && syntax::precedence(e.op.text) > 2 && e.op.text != "&&" &&
        e.op.text != "||" &&
        !(syntax::precedence(e.op.text) == 8 || syntax::precedence(e.op.text) == 9)) {
        auto lhs = hint(e.args[0]);
        if (e.op.text == "<<" || e.op.text == ">>")
            return lhs;
        auto rhs = hint(e.args[1]);
        if (!lhs && !rhs)
            return {};
    }
    if (e.kind == Expr::Conditional) {
        auto a = hint(e.args[1]), b = hint(e.args[2]);
        if (!a && !b)
            return {};
    }
    if (e.kind == Expr::Array)
        return {};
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
        if (!t)
            t = types[expected].kind == Kind::Integer ? expected : natural(v);
        if (!v.fits(types[t].size * 8, types[t].is_signed))
            type_error(D::err_literal_range, id, t == expected ? expected : TypeId{},
                       {s, types[t].name});
        h.bits = v.low_bits();
    }
    return t;
}

// Calculate the default type without binding contextual operands. For
// [1u8, 2] the typed first element fixes the entire default to u8[2].
// Ranking each integer independently would spuriously tie it with i32[2].
TypeId Checker::array_hint(ExprId id) {
    TypeId typed, defaults;
    auto join = [&](TypeId &current, TypeId next) {
        if (!next || next == null_type || next == never_type || next == current)
            return;
        if (!current)
            current = next;
        else if (types[current].numeric() && types[next].numeric())
            current = types.common(current, next);
        else
            current = error_type;
    };
    auto &elements = tree.exprs[id].args;
    for (auto child : elements) {
        auto &e = tree.exprs[child];
        if (e.kind == Expr::Array)
            join(typed, array_hint(child));
        else if (auto t = hint(child))
            join(typed, t);
        else if (auto n = exact(child)) {
            auto symbol = p.expr(child).symbol;
            join(defaults, symbol ? symbols[symbol].type : natural(*n));
        } else if (e.kind == Expr::Literal && e.literal == TokenKind::Float)
            join(defaults, builtin(Builtin::F64));
    }
    auto element = typed ? typed : defaults;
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
    if (auto v = exact(id)) {
        if (t.kind != Kind::Integer || !v->fits(t.size * 8, t.is_signed))
            return -1;
        auto constant = p.expr(id).symbol;
        auto def = constant ? symbols[constant].type : natural(*v);
        return def == expected ? 0 : 1;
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
            if (e.op.text == "<<" || e.op.text == ">>") {
                if (auto n = exact(right);
                    n && (!n->fits(32, false) || n->low_bits() >= t.size * 8))
                    return -1;
                return l;
            }
            auto r = argument_rank(right, expected);
            return r < 0 ? -1 : std::max(l, r);
        }
        inferred = expression(id);
    }
    return types.rank(inferred, expected);
}
} // namespace huc::front

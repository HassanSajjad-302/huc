#include "front/sema/Checker.h"

namespace huc::front {
using syntax::Expr;

// The parser restricts this grammar to integers, characters and a leading
// minus. A suffix binds before negation. In particular -1u8 has value 255.
std::optional<Integer> Checker::literal_value(ExprId id) {
    auto &e = tree.exprs[id];
    auto before = d.error_count();
    auto type = expression(id);
    auto &t = types[type];
    if (t.kind != Kind::Integer || d.error_count() != before)
        return {};
    auto &h = p.expr(id);
    if (e.kind == Expr::Unary && h.op == Op::Unary) {
        h.bits = -p.expr(e.args.front()).bits & t.mask();
        h.constant = true;
        h.op = Op::Value;
    }
    return Integer::from_bits(h.bits, t.size * 8, t.is_signed);
}

void Checker::enumeration(DeclId key) {
    auto &decl = tree.decls[key];
    auto repr = type(decl.type);
    if (types[repr].kind != Kind::Integer) {
        if (repr != error_type)
            d.report(D::err_object_type, tree.types[decl.type].span,
                     {types[repr].name, "an enum representation"});
        return;
    }
    auto symbol = declare(key, SymbolKind::Type);
    auto id = types.enumeration(decl.name.text, symbol, repr);
    symbols[symbol].type = id;
    auto &t = types[id];
    Integer next("0");
    for (auto child : decl.members) {
        poll(req.cancellation);
        auto &m = tree.decls[child];
        auto value = next;
        bool alias = false;
        auto site = m.name.span;
        if (m.value) {
            auto &init = tree.exprs[m.value];
            site = init.span;
            if (init.kind == Expr::Symbol || init.kind == Expr::Binary) {
                auto ref = init.kind == Expr::Symbol ? m.value : init.args.front();
                auto &path = tree.exprs[ref].path;
                if (path.parts.front().text != t.name) {
                    d.report(D::err_type_mismatch, path.span(), {path.parts.front().text, t.name});
                    continue;
                }
                refer(path.parts.front().span, symbol);
                auto &name = path.parts.back();
                auto prev = p.member(id, name.text);
                if (!prev) {
                    d.report(D::err_unknown_member, name.span, {t.name, name.text});
                    continue;
                }
                refer(name.span, prev);
                auto &h = p.expr(ref);
                h.checked = h.constant = true;
                h.op = Op::Value;
                h.type = id;
                h.symbol = prev;
                h.bits = symbols[prev].value;
                value = Integer::from_bits(h.bits, t.size * 8, t.is_signed);
                alias = init.kind == Expr::Symbol;
                if (!alias) {
                    auto offset = literal_value(init.args[1]);
                    if (!offset)
                        continue;
                    value = value.apply(init.op.text, *offset);
                }
            } else {
                if (init.literal == syntax::TokenKind::Character && repr != char_type) {
                    d.report(D::err_type_mismatch, site, {"c8", types[repr].name});
                    continue;
                }
                auto n = literal_value(m.value);
                if (!n)
                    continue;
                value = *n;
            }
        }
        if (!value.fits(t.size * 8, t.is_signed)) {
            d.report(D::err_literal_range, site, {value.str(), types[repr].name});
            continue;
        }
        auto sym = declare(child, SymbolKind::Constant, id, id);
        auto [prior, unique] = t.members.emplace(m.name.text, sym);
        if (!unique) {
            duplicate(m.name, prior->second);
            continue;
        }
        auto bits = value.low_bits() & t.mask();
        symbols[sym].value = bits;
        if (m.value) {
            auto &h = p.expr(m.value);
            h.checked = h.constant = true;
            h.type = id;
            h.op = Op::Value;
            h.bits = bits;
        }
        if (alias)
            continue;
        next = value.apply("+", Integer("1"));
        auto [original, distinct] = t.enumerators.emplace(bits, sym);
        if (!distinct) {
            auto &first = symbols[original->second];
            auto &msg = d.report(D::err_enum_value, site, {value.str(), m.name.text, first.name});
            if (m.value)
                msg.explain("write " + m.name.text + " = " + t.name + "::" + first.name +
                            " for an alias");
            else
                msg.explain("assign an unused value to '" + m.name.text + "'");
            msg.note(D::note_declaration, first.span, {first.name});
        }
    }
}
} // namespace huc::front

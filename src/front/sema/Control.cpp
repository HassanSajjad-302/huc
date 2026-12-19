#include "front/sema/Checker.h"
#include <algorithm>

namespace huc::front {
using syntax::Expr;
using syntax::Stmt;

void Checker::collect_labels(StmtId block) {
    // All labels in the containing block are in scope at its first
    // statement. Keep let declarations in order without binding names
    // early. Shadowed and delayed locals matter at a jump too.
    auto &scope = scopes.back();
    for (auto id : tree.statements[block].statements) {
        auto &s = tree.statements[id];
        auto &name = s.label;
        if (name) {
            auto [it, inserted] = scope.labels.try_emplace(name.text);
            if (!inserted) {
                duplicate(name, it->second.symbol);
            } else {
                for (auto parent = std::next(scopes.rbegin()); parent != scopes.rend(); ++parent) {
                    auto outer = parent->labels.find(name.text);
                    if (outer != parent->labels.end()) {
                        d.report(D::err_label_shadow, name.span, {name.text})
                            .note(D::note_declaration, symbols[outer->second.symbol].span,
                                  {name.text});
                        break;
                    }
                }
                auto sym = symbols.add({SymbolKind::Label, name.text,
                                        symbols[function].qualified + "::" + name.text, name.span,
                                        void_type, module});
                p.references.push_back({name.span, sym, true});
                it->second = {id, sym, scope.declarations.size()};
            }
        }
        if (s.kind == Stmt::Binding)
            scope.declarations.push_back(s.binding);
    }
}

void Checker::jump(StmtId id) {
    auto &s = tree.statements[id];
    auto &h = p.stmt(id);
    auto &name = s.root;
    auto kind = s.kind == Stmt::Break ? "break" : "continue";
    if (!name) {
        if (loops.empty())
            d.report(D::err_loop_control, s.span, {kind});
        else
            h.target = loops.back();
        return;
    }
    for (size_t n = scopes.size(); n-- > 0;) {
        auto &scope = scopes[n];
        auto it = scope.labels.find(name.text);
        if (it == scope.labels.end())
            continue;
        auto &label = it->second;
        refer(name.span, label.symbol);
        h.target = label.statement;
        if (s.kind != Stmt::Goto) {
            if (std::find(loops.begin(), loops.end(), h.target) == loops.end())
                d.report(D::err_loop_target, name.span, {name.text, kind})
                    .note(D::note_declaration, symbols[label.symbol].span, {name.text});
        } else if (label.bindings > scope.seen) {
            auto &skipped = tree.decls[scope.declarations[scope.seen]].name;
            d.report(D::err_jump_binding, name.span, {name.text, skipped.text})
                .note(D::note_declaration, skipped.span, {skipped.text})
                .note(D::note_declaration, symbols[label.symbol].span, {name.text});
        } else {
            for (size_t i = n; i < scopes.size(); ++i) {
                auto &from = scopes[i];
                for (size_t j = i == n ? label.bindings : 0; j < from.seen; ++j)
                    h.leaving.push_back(p.binding(from.declarations[j]));
            }
        }
        return;
    }
    d.report(D::err_unknown_label, name.span, {name.text});
}

void Checker::switch_statement(StmtId id) {
    auto &s = tree.statements[id];
    auto &info = p.stmt(id);
    for (auto &attr : s.attributes)
        d.report(D::err_attribute_target, attr.span, {attr.name.text, "switch"});
    auto type = expression(s.expr);
    check_read(s.expr);
    auto &t = types[type];
    const bool selector = t.kind == Kind::Integer || t.kind == Kind::Bool || t.kind == Kind::Enum;
    if (!selector && type != error_type)
        d.report(D::err_object_type, where(s.expr), {t.name, "a switch selector"});

    std::map<uint64_t, Span> covered;
    auto case_value = [&](ExprId e) -> std::optional<uint64_t> {
        auto &item = tree.exprs[e];
        if (item.kind == Expr::Symbol) {
            auto sym = resolve_name(e).symbol;
            if (!sym)
                return {};
            auto &decl = symbols[sym];
            if (decl.kind == SymbolKind::Constant) {
                if (t.kind == Kind::Enum && decl.type == type) {
                    expression(e);
                    return decl.value;
                }
                if (t.kind == Kind::Integer && decl.foreign) {
                    if (auto n = exact(e)) {
                        auto before = d.error_count();
                        expression(e, type);
                        if (before == d.error_count())
                            return n->low_bits() & t.mask();
                        return {};
                    }
                }
            }
        } else if (item.literal == syntax::TokenKind::Keyword) {
            if (type == bool_type) {
                expression(e);
                return p.expr(e).bits;
            }
        } else if (t.kind == Kind::Integer) {
            auto n = literal_value(e);
            if (!n)
                return {};
            if (!n->fits(t.size * 8, t.is_signed)) {
                d.report(D::err_literal_range, item.span, {n->str(), t.name});
                return {};
            }
            return n->low_bits() & t.mask();
        }
        d.report(D::err_case_value, item.span, {text(e), t.name});
        return {};
    };
    auto show = [&](uint64_t value) -> std::string {
        if (type == bool_type)
            return value ? "true" : "false";
        if (t.kind == Kind::Enum)
            return t.name + "::" + symbols[t.enumerators.at(value)].name;
        return Integer::from_bits(value, t.size * 8, t.is_signed).str();
    };
    bool complete = false, valid = selector;
    for (auto &arm : s.arms) {
        auto &h = info.arms.emplace_back();
        h.attrs = attributes(arm.attributes, On::Branch);
        complete |= arm.values.empty();
        if (selector) {
            for (auto e : arm.values) {
                poll(req.cancellation);
                auto bits = case_value(e);
                if (!bits) {
                    valid = false;
                    continue;
                }
                auto [first, fresh] = covered.emplace(*bits, where(e));
                if (!fresh) {
                    auto name = show(*bits);
                    d.report(D::err_duplicate_case, where(e), {name})
                        .note(D::note_case, first->second, {name});
                    valid = false;
                }
                h.values.push_back(*bits);
            }
        }
        statement(arm.body);
    }
    if (!valid || complete)
        return;
    auto missing = [&](uint64_t value) {
        auto keyword = s.span;
        keyword.end = keyword.begin + 6;
        d.report(D::err_switch_coverage, keyword, {show(value)})
            .explain("add a case or a final else arm");
    };
    if (t.kind == Kind::Enum) {
        for (auto &[value, member] : t.enumerators) {
            if (!covered.contains(value)) {
                missing(value);
                break;
            }
        }
    } else {
        // Search the sorted bit patterns for a gap. Even a full-width
        // selector never requires a 2^64 counter or a domain-sized table.
        auto last = type == bool_type ? uint64_t{1} : t.mask();
        uint64_t next = 0;
        for (auto &[value, span] : covered) {
            if (value != next)
                break;
            if (value == last)
                return;
            ++next;
        }
        missing(next);
    }
}
} // namespace huc::front

#include "front/diagnostics/Warnings.h"
#include <algorithm>

namespace huc::front::warning {
void Analyzer::globals() {
    if (!d.enabled(D::warn_global_order))
        return;
    std::map<SymbolId, size_t> indices;
    for (size_t i = 0; i < p.globals.size(); ++i)
        indices[p.globals[i]] = i;
    struct Call {
        SymbolId from, to;
        Span where;
    };
    for (size_t i = 0; i < p.globals.size(); ++i) {
        auto root = p.globals[i];
        auto &g = p.symbols[root];
        if (g.constant)
            continue;
        std::vector<Call> chain;
        std::set<SymbolId> visited, reported;
        std::function<void(SymbolId, ExprId)> scan;
        std::function<void(SymbolId, StmtId)> body;
        std::function<void(SymbolId, SymbolId, Span)> call;
        call = [&](SymbolId parent, SymbolId child, Span where) {
            if (!child || !visited.insert(child).second || chain.size() >= 128)
                return;
            auto &f = p.symbols[child];
            if (f.foreign || !f.definition)
                return;
            chain.push_back({parent, child, where});
            for (auto &field : f.initializers)
                if (field.value)
                    scan(child, field.value);
            body(child, p.definition(child).body);
            chain.pop_back();
        };
        body = [&](SymbolId parent, StmtId id) {
            if (!id)
                return;
            auto &s = tree.statements[id];
            if (s.binding)
                scan(parent, tree.decls[s.binding].value);
            if (s.expr)
                scan(parent, s.expr);
            for (auto child : s.statements)
                body(parent, child);
            for (auto &arm : s.arms)
                body(parent, arm.body);
            body(parent, s.init);
            body(parent, s.body);
            body(parent, s.otherwise);
            for (auto expr : s.updates)
                scan(parent, expr);
        };
        scan = [&](SymbolId parent, ExprId id) {
            if (!id)
                return;
            auto &h = p.expr(id);
            auto &node = tree.exprs[id];
            if (h.op == Op::Address) {
                p.each_address_input(node.args[0], [&](ExprId input) { scan(parent, input); });
                return;
            }
            if (h.op == Op::Variable && indices.contains(h.symbol) && indices.at(h.symbol) > i &&
                reported.insert(h.symbol).second) {
                auto &late = p.symbols[h.symbol];
                auto &msg = d.report(D::warn_global_order, node.span, {g.name, late.name});
                msg.note(D::note_declaration, g.span, {g.name});
                for (auto &edge : chain)
                    msg.note(D::note_call, edge.where,
                             {p.symbols[edge.from].name, p.symbols[edge.to].name});
                msg.note(D::note_declaration, late.span, {late.name});
            }
            if (auto it = p.constant_choices.find(id); it != p.constant_choices.end()) {
                scan(parent, node.args[0]);
                if (h.op == Op::Conditional)
                    scan(parent, node.args[it->second ? 1 : 2]);
                else if (it->second != (node.op.text == "||"))
                    scan(parent, node.args[1]);
            } else
                for (auto arg : node.args)
                    scan(parent, arg);
            if ((h.op == Op::Call || h.op == Op::Construct) && !h.dispatch)
                call(parent, h.symbol, node.span);
        };
        if (auto init = p.definition(root).value)
            scan(root, init);
        else
            call(root, p.default_init(g.type), g.span);
    }
}

void Analyzer::expression(ExprId id, bool address) {
    if (!id)
        return;
    auto &h = p.expr(id);
    auto &e = tree.exprs[id];
    if (!h.checked)
        return;
    switch (h.op) {
    case Op::Assign: {
        check_replace(id);
        auto &lhs = p.expr(e.args[0]);
        if (fn && p.definition(fn).kind == syntax::Decl::Constructor &&
            (lhs.op != Op::Variable || p.symbols[lhs.symbol].kind == SymbolKind::Global))
            check_escape(e.args[1], false);
        break;
    }
    case Op::InitAt:
        check_replace(id);
        [[fallthrough]];
    case Op::DropAt:
    case Op::VolatileLoad:
    case Op::VolatileStore: {
        auto pointer = e.args[1];
        auto element = type(pointer).element;
        auto &base = p.types[element];
        if (base.dynamic && base.inheritable) {
            if (h.op == Op::DropAt && base.drop_slot < 0)
                d.report(D::warn_drop_base, e.span, {base.name})
                    .note(D::note_declaration, p.symbols[base.declaration].span, {base.name});
            if (h.op == Op::InitAt) {
                std::vector<Access> inputs;
                addresses(pointer, inputs);
                for (auto &[place, source] : inputs) {
                    auto from = p.expr(source).type;
                    if (from == element || !p.types.derived(from, element))
                        continue;
                    d.report(D::warn_init_base, e.span, {base.name})
                        .note(D::note_source, site(source));
                    break;
                }
            }
        }
        check_bytes(pointer, element, e.span);
        break;
    }
    case Op::Address:
        expression(e.args[0], true);
        return;
    case Op::Index: {
        auto base = e.args[0], idx = e.args[1];
        if (type(base).kind == Kind::Array && !p.checked_indices.contains(id)) {
            auto length = type(base).count;
            if (auto n = number(idx);
                n && (*n < 0 || uint64_t(*n) > length || (!address && uint64_t(*n) == length))) {
                auto &msg =
                    d.report(D::warn_array_bounds, site(idx),
                             {std::to_string(*n),
                              (address ? "0..=" : "0..") + std::to_string(length), text(base)});
                if (auto sym = p.expr(base).symbol)
                    msg.note(D::note_declaration, p.symbols[sym].span, {p.symbols[sym].name});
            }
        } else if (type(base).pointer() && !address && !type(id).aggregate())
            check_bytes(base, h.type, e.span, idx);
        break;
    }
    case Op::Deref:
        if (!address && !type(id).aggregate())
            check_bytes(e.args[0], h.type, e.span);
        break;
    case Op::Conditional:
        if (type(id).advanced &&
            (h.transfer == Transfer::Discard || h.transfer == Transfer::Observe)) {
            for (size_t i : {1, 2}) {
                auto arm = e.args[i];
                if (p.expr(arm).transfer == Transfer::Relocate && p.expr(arm).root) {
                    d.report(D::warn_conditional_move, site(arm), {text(arm)})
                        .note(D::note_branch, e.op.span, {text(arm)});
                    break;
                }
            }
        }
        expression(e.args[0]);
        if (auto it = p.constant_choices.find(id); it != p.constant_choices.end())
            expression(e.args[it->second ? 1 : 2]);
        else if (auto n = number(e.args[0]))
            expression(e.args[*n ? 1 : 2]);
        else {
            expression(e.args[1]);
            expression(e.args[2]);
        }
        return;
    case Op::Binary:
        if (e.op.text == "&&" || e.op.text == "||") {
            expression(e.args[0]);
            auto n = number(e.args[0]);
            if (auto it = p.constant_choices.find(id); it != p.constant_choices.end())
                n = it->second;
            if (!n || bool(*n) != (e.op.text == "||"))
                expression(e.args[1]);
            return;
        }
        break;
    default:
        break;
    }
    for (auto arg : e.args)
        expression(arg);
}
void Analyzer::statement(StmtId id) {
    if (!id)
        return;
    auto &s = tree.statements[id];
    if (s.binding)
        expression(tree.decls[s.binding].value);
    if (s.expr) {
        if (s.kind == syntax::Stmt::Return)
            check_escape(s.expr, true);
        expression(s.expr);
    }
    bool skip = false;
    for (auto child : s.statements) {
        auto &stmt = tree.statements[child];
        if (skip && !stmt.label)
            continue;
        statement(child);
        skip = stmt.kind == syntax::Stmt::Return || stmt.kind == syntax::Stmt::Break ||
               stmt.kind == syntax::Stmt::Continue || stmt.kind == syntax::Stmt::Goto ||
               (stmt.expr && p.expr(stmt.expr).type == never_type);
    }
    for (auto &arm : s.arms)
        statement(arm.body);
    statement(s.init);
    auto condition = s.expr ? number(s.expr) : std::nullopt;
    if (!condition || *condition)
        statement(s.body);
    if (!condition || !*condition)
        statement(s.otherwise);
    for (auto update : s.updates)
        expression(update);
}
void Analyzer::run(const mir::Unit &unit) {
    globals();
    for (auto sym : p.globals)
        expression(p.definition(sym).value);
    for (auto id : p.functions) {
        fn = id;
        if (!p.symbols[id].definition)
            continue;
        for (auto &init : p.symbols[id].initializers)
            if (init.value) {
                if (init.field)
                    check_escape(init.value, false);
                expression(init.value);
            }
        statement(p.definition(id).body);
    }
    for (auto &body : unit.bodies)
        if (body.symbol)
            empty_cleanup(body);
    optional(unit);
}
} // namespace huc::front::warning

namespace huc::front {
void warnings(const Program &p, const mir::Unit &unit, const Sources &s, Diagnostics &d) {
    if (!d.stopped())
        warning::Analyzer(p, s, d).run(unit);
}
} // namespace huc::front

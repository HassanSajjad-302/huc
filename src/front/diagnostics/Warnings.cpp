#include "front/diagnostics/Warnings.h"
#include <algorithm>

namespace huc::front::warning {
// The default warnings and the global order check visit the same full
// expressions. Keep the return context for the escape check.
template <class F> void Analyzer::statements(StmtId id, const F &visit) const {
    if (!flow.runs(id))
        return;
    auto &s = tree.statements[id];
    if (s.binding)
        visit(tree.decls[s.binding].value, false);
    statements(s.init, visit);
    if (s.expr)
        visit(s.expr, s.kind == syntax::Stmt::Return);
    for (auto child : s.statements)
        statements(child, visit);
    for (auto &arm : s.arms)
        statements(arm.body, visit);
    statements(s.body, visit);
    statements(s.otherwise, visit);
    for (auto update : s.updates)
        visit(update, false);
}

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
        auto full = [&](SymbolId parent, ExprId id) {
            each_evaluation(id, [&](ExprId part) { scan(parent, part); });
        };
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
                    full(child, field.value);
            statements(p.definition(child).body, [&](ExprId id, bool) { full(child, id); });
            chain.pop_back();
        };
        scan = [&](SymbolId parent, ExprId id) {
            if (!flow.runs(id) || p.expr(id).op == Op::Old)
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
            for (auto arg : node.args)
                scan(parent, arg);
            if ((h.op == Op::Call || h.op == Op::Construct) && !h.dispatch && !flow.interrupted(id))
                call(parent, h.symbol, node.span);
        };
        if (auto init = p.definition(root).value)
            full(root, init);
        else
            call(root, p.default_init(g.type), g.span);
    }
}

namespace {
// Inspect only the outer operation. A short-circuit operator can
// conditionally run its right operand. A comparison can't do that.
bool can_discard(const Program &p, ExprId id) {
    auto &h = p.expr(id);
    auto &e = p.tree.exprs[id];
    if (h.type == void_type || h.type == never_type || h.volatile_ ||
        h.transfer == Transfer::Relocate || (!h.place && p.types[h.type].advanced))
        return true;
    if (h.op == Op::Old)
        return can_discard(p, e.args[0]);
    if (e.short_circuit_binary())
        return can_discard(p, e.args[1]);
    if (h.op == Op::Conditional)
        return can_discard(p, e.args[1]) || can_discard(p, e.args[2]);
    return h.op == Op::Assign || h.op == Op::Call || h.op == Op::Construct ||
           h.op == Op::LogicalCopy || h.op == Op::Take || h.op == Op::VolatileLoad;
}

void report_discard(const Program &p, ExprId id, Diagnostics &d) {
    auto &e = p.tree.exprs[id];
    bool op = e.kind == syntax::Expr::Binary || e.kind == syntax::Expr::Unary;
    auto &message = d.report(D::warn_discarded_value, op ? e.op.span : e.span,
                             {op ? "'" + e.op.text + "'" : "this expression"});
    if (e.kind == syntax::Expr::Binary && e.op.text == "==") {
        auto &left = p.expr(e.args[0]);
        if (left.place && left.writable && left.type == p.expr(e.args[1]).type)
            message.explain("did you mean '='?");
    } else if (p.expr(id).op == Op::Function &&
               p.types[p.expr(id).type].signature.parameters.empty())
        message.explain("call it with '()'");
}

} // namespace

// Compiler-only bodies have no printed counterpart. Check those bodies
// through the same statement extents, without repeating the whole-program
// warning analysis for a private workspace.
void discarded_values(const Program &p, const mir::Unit &unit, const Sources &sources,
                      Diagnostics &d, const Reachability *flow) {
    if (!d.enabled(D::warn_discarded_value))
        return;
    std::optional<Reachability> private_flow;
    for (auto &body : unit.bodies) {
        for (auto &extent : body.statements) {
            auto &s = p.tree.statements[extent.statement];
            auto check = [&](ExprId id) {
                if (can_discard(p, id))
                    return;
                if (!flow)
                    flow = &private_flow.emplace(p, unit, sources, d);
                if (flow->runs(extent.statement) && flow->finishes(id))
                    report_discard(p, id, d);
            };
            if (s.kind == syntax::Stmt::Expression)
                check(s.expr);
            for (auto update : s.updates)
                check(update);
        }
    }
}

bool Analyzer::only_selects(ExprId id) const {
    auto &e = tree.exprs[id];
    return p.expr(id).op == Op::Assign && e.op.text == "=" && !type(e.args[0]).advanced;
}
void Analyzer::expression(ExprId id, bool address) {
    if (!flow.runs(id))
        return;
    auto &h = p.expr(id);
    auto &e = tree.exprs[id];
    if (!h.checked || h.op == Op::Old)
        return;
    // A result can alias its reserved slot even if a later operand stops.
    if (h.op == Op::Assign || h.op == Op::InitAt)
        check_replace(id);
    if (flow.interrupted(id)) {
        if (only_selects(id))
            undefined.erase(e.args[0]);
        for (auto arg : e.args)
            expression(arg, arg == e.args[0] && only_selects(id));
        return;
    }
    switch (h.op) {
    case Op::Assign:
        check_store(path(e.args[0]), e.args[1]);
        break;
    case Op::InitAt:
    case Op::VolatileStore:
        check_store(pointee(e.args[1]), e.args[2]);
        [[fallthrough]];
    case Op::DropAt:
    case Op::VolatileLoad: {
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
        if ((h.op != Op::DropAt || base.advanced) && check_bytes(pointer, element, e.span))
            undefined.erase(id);
        break;
    }
    case Op::Address:
        expression(e.args[0], true);
        return;
    case Op::Index:
    case Op::Deref:
        if (type(e.args[0]).pointer() && !address && !type(id).aggregate() &&
            check_bytes(e.args[0], h.type, e.span, h.op == Op::Index ? e.args[1] : ExprId{}))
            undefined.erase(id); // One report is enough.
        break;
    case Op::Binary:
        // The checker decides a comparison with a number that lies outside
        // the type of the other operand.
        if (h.constant && d.enabled(D::warn_constant_comparison))
            for (auto arg : e.args)
                if (!p.expr(arg).constant && !number(arg))
                    d.report(D::warn_constant_comparison, e.span,
                             {text(id), h.bits ? "true" : "false", type(arg).name});
        break;
    case Op::Conditional:
        if (type(id).advanced &&
            (h.transfer == Transfer::Discard || h.transfer == Transfer::Observe)) {
            for (size_t i : {1, 2}) {
                auto arm = e.args[i];
                if (p.expr(arm).transfer == Transfer::Relocate && p.expr(arm).root &&
                    flow.finishes(arm)) {
                    d.report(D::warn_conditional_move, site(arm), {text(arm)})
                        .note(D::note_branch, e.op.span, {text(arm)});
                    break;
                }
            }
        }
        break;
    default:
        break;
    }
    check_operation(id);
    for (auto arg : e.args)
        expression(arg);
}
void Analyzer::check_operation(ExprId id) {
    auto found = undefined.find(id);
    if (found == undefined.end())
        return;
    auto &issue = found->second;
    if (issue.code != D::err_constant_index) {
        if (!d.enabled(D::warn_undefined_operation))
            return;
        d.report(D::warn_undefined_operation, issue.site, {issue.reason});
        // The later optional check need not say the same access may be null.
        if (d.enabled(D::warn_null_dereference))
            seen.emplace(D::warn_null_dereference, site(id));
        return;
    }
    auto &msg = d.report(D::warn_array_bounds, issue.site,
                         {issue.arguments[0], issue.arguments[1], issue.reason});
    if (auto sym = p.expr(tree.exprs[id].args[0]).symbol)
        msg.note(D::note_declaration, p.symbols[sym].span, {p.symbols[sym].name});
}
void Analyzer::run(const mir::Unit &unit) {
    find_addresses();
    globals();
    constant::Evaluator evaluator(p, d, sources);
    const bool enabled = d.enabled(D::warn_undefined_operation) || d.enabled(D::warn_array_bounds);
    auto full = [&](ExprId id, bool constant = false) {
        undefined.clear();
        if (enabled && !constant && flow.runs(id))
            for (auto &issue : evaluator.undefined(id))
                undefined.emplace(issue.operation, std::move(issue));
        each_evaluation(id, [&](ExprId part) { expression(part); });
    };
    for (auto sym : p.globals)
        full(p.definition(sym).value, p.symbols[sym].constant);
    std::set<ExprId> visited; // Several inits can share a field default.
    for (auto id : p.functions) {
        fn = id;
        if (!p.symbols[id].definition)
            continue;
        for (auto &init : p.symbols[id].initializers)
            if (init.value && visited.insert(init.value).second) {
                check_escape(init.value, false);
                full(init.value);
            }
        statements(p.definition(id).body, [&](ExprId value, bool returned) {
            if (returned)
                check_escape(value, true);
            full(value);
        });
    }
    discarded_values(p, unit, sources, d, &flow);
    optional(unit);
}
} // namespace huc::front::warning

namespace huc::front {
void warnings(const Program &p, const mir::Unit &unit, const Sources &s, Diagnostics &d) {
    if (d.stopped())
        return;
    warning::Reachability flow(p, unit, s, d);
    warning::Analyzer(p, s, d, flow).run(unit);
}
} // namespace huc::front

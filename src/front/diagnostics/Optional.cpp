#include "front/diagnostics/Warnings.h"
#include <algorithm>

namespace huc::front::warning {
using syntax::Decl;
using syntax::Stmt;

class OptionalChecks {
    Analyzer &a;
    const Program &p;
    const syntax::Tree &tree;
    const Symbol &fn;
    const syntax::Decl &decl;
    Diagnostics &d;
    std::set<Path> nonnull;

    bool unique(D code, Span site) { return d.enabled(code) && a.seen.emplace(code, site).second; }
    bool known_null(ExprId id) const {
        for (unsigned i = 0; id && i < 128; ++i) {
            auto &h = p.expr(id);
            if (nonnull.contains(a.path(id)))
                return false;
            if (h.op == Op::Value)
                return !h.bits;
            if (h.op == Op::Cast || h.op == Op::Old)
                id = tree.exprs[id].args.front();
            else
                id = a.fixed(id);
        }
        return false;
    }

    void access(ExprId pointer, Span site) {
        if (known_null(pointer) && unique(D::warn_null_dereference, site))
            d.report(D::warn_null_dereference, site, {a.text(pointer)});
    }

    void release(ExprId arg) {
        if (decl.kind != Decl::Drop)
            return;
        auto copy = p.types[fn.owner].copy;
        auto &field = p.expr(arg);
        if (!copy || !p.symbols[copy].attrs.fieldwise || field.op != Op::Field ||
            p.symbols[field.symbol].owner != fn.owner)
            return;
        auto &resource = p.symbols[field.symbol];
        auto site = p.symbols[copy].span;
        if (unique(D::warn_shallow_copy, site))
            d.report(D::warn_shallow_copy, site, {p.types[fn.owner].name, resource.name})
                .note(D::note_declaration, resource.span, {resource.name});
    }

    void full_expression(ExprId id) {
        a.each_evaluation(id, [&](ExprId part) { expression(part); });
    }

    void expression(ExprId id, bool address = false) {
        if (!a.flow.runs(id) || p.expr(id).op == Op::Old)
            return;
        auto &h = p.expr(id);
        auto &e = tree.exprs[id];
        auto &args = e.args;
        if (a.flow.interrupted(id)) {
            for (auto arg : args)
                expression(arg, arg == args[0] && a.only_selects(id));
            return;
        }
        if (h.op == Op::Address) {
            expression(args[0], true);
            return;
        }
        if (e.short_circuit_binary()) {
            expression(args[0]);
            guarded(args[0], e.op.text == "&&", [&] { expression(args[1]); });
            return;
        }
        if (h.op == Op::Assign) {
            expression(args[0], true);
            expression(args[1]);
            return;
        }
        for (auto arg : args)
            expression(arg);
        if ((h.op == Op::Deref || h.arrow) && !address)
            access(args.front(), e.span);
        if (h.op == Op::Call && h.symbol && p.symbols[h.symbol].foreign && args.size() > 1) {
            auto &name = p.symbols[h.symbol].name;
            if (name == "free" || name == "fclose" || name == "close" || name == "closedir")
                release(args[1]);
        }
        if (h.op == Op::DropAt && p.types[a.type(args[1]).element].advanced)
            release(args[1]);
        if (h.op == Op::VolatileLoad || h.op == Op::VolatileStore)
            access(args[1], e.span);
    }

    template <class F> void guarded(ExprId condition, bool yes, F run) {
        auto &e = tree.exprs[condition];
        auto &h = p.expr(condition);
        if (h.op == Op::Binary && e.op.text == (yes ? "!=" : "==")) {
            auto left = e.args[0], right = e.args[1];
            auto is_null = [&](ExprId id) {
                return tree.exprs[id].kind == syntax::Expr::Literal &&
                       tree.exprs[id].op.text == "null";
            };
            auto pointer = is_null(right) ? a.path(left) : is_null(left) ? a.path(right) : Path{};
            bool bound = pointer && nonnull.insert(pointer).second;
            run();
            if (bound)
                nonnull.erase(pointer);
        } else if (yes && a.type(condition).pointer()) {
            auto pointer = a.path(condition);
            bool bound = pointer && nonnull.insert(pointer).second;
            run();
            if (bound)
                nonnull.erase(pointer);
        } else
            run();
    }

    void statement(StmtId id) {
        if (!a.flow.runs(id))
            return;
        auto &s = tree.statements[id];
        if (s.binding)
            full_expression(tree.decls[s.binding].value);
        statement(s.init);
        full_expression(s.expr);
        auto visit = [&] {
            statement(s.body);
            for (auto update : s.updates)
                full_expression(update);
        };
        if (s.expr && s.body) {
            guarded(s.expr, true, visit);
            if (s.otherwise)
                guarded(s.expr, false, [&] { statement(s.otherwise); });
        } else
            visit();
        for (auto &arm : s.arms)
            statement(arm.body);
        for (auto child : s.statements)
            statement(child);
    }

  public:
    OptionalChecks(Analyzer &a, SymbolId id)
        : a(a), p(a.p), tree(a.tree), fn(p.symbols[id]), decl(p.definition(id)), d(a.d) {}
    void run() { statement(decl.body); }
};

void Analyzer::optional(const mir::Unit &unit) {
    if (!d.enabled(D::warn_null_dereference) && !d.enabled(D::warn_shallow_copy))
        return;
    for (auto &body : unit.bodies)
        if (body.symbol)
            OptionalChecks(*this, body.symbol).run();
}
} // namespace huc::front::warning

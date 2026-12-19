#include "front/diagnostics/Warnings.h"
#include <algorithm>

namespace huc::front::warning {
namespace {
struct Ended {
    ExprId source;
    Span site;
    bool moved;
    bool indexed;
};
using State = std::map<Path, Ended>;
using syntax::Decl;
using syntax::Stmt;
} // namespace

// Evidence for the opt-in warnings is deliberately separate from the
// mandatory active-state analysis. Losing track of an alias or a repair
// must never change which programs compile or the generated cleanup.
class OptionalChecks {
    Analyzer &a;
    const Program &p;
    const syntax::Tree &tree;
    const mir::Body &body;
    const Symbol &fn;
    const syntax::Decl &decl;
    Diagnostics &d;
    std::set<std::pair<std::string, std::string>> distinct;
    std::set<Path> nonnull;
    std::map<SymbolId, Span> cleanups;

    bool unique(D code, Span site) { return d.enabled(code) && a.seen.emplace(code, site).second; }
    void restore(State &state, const Path &place) {
        if (!place)
            return;
        std::erase_if(state, [&](auto &item) { return place.contains(item.first); });
    }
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

    void access(ExprId pointer, Span site, const State &state, bool dereference) {
        if (dereference && known_null(pointer) && unique(D::warn_null_dereference, site))
            d.report(D::warn_null_dereference, site, {a.text(pointer)});
        auto path = a.pointee(pointer);
        if (!path)
            return;
        for (auto &[where, event] : state) {
            if (!where.contains(path))
                continue;
            auto code = event.moved ? D::warn_dangling : D::warn_inactive_access;
            if (!unique(code, site))
                return;
            auto name = a.text(pointer);
            if (event.moved)
                d.report(code, site, {name})
                    .note(D::note_moved, event.site, {a.text(event.source)});
            else
                d.report(code, site, {dereference ? "dereference" : "call", name})
                    .note(D::note_ended, event.site, {a.text(event.source)});
            return;
        }
    }
    void overlap(ExprId left, ExprId right) {
        auto &dst = tree.exprs[left];
        if (p.expr(left).op != Op::Index || !a.type(left).advanced)
            return;
        if (p.expr(right).op == Op::Take || p.expr(right).op == Op::LogicalCopy)
            right = tree.exprs[right].args.front();
        auto &src = tree.exprs[right];
        if (p.expr(right).op != Op::Index)
            return;
        auto base = a.path(dst.args[0]);
        if (!base || base != a.path(src.args[0]))
            return;
        auto i = dst.args[1], j = src.args[1];
        if (a.number(i) && a.number(j))
            return;
        auto x = a.fingerprint(i), y = a.fingerprint(j);
        if (x == y || distinct.contains(std::minmax(x, y)))
            return;
        if (unique(D::warn_overlap, src.span))
            d.report(D::warn_overlap, src.span, {a.text(right), a.text(left)})
                .note(D::note_cleanup, dst.span, {a.text(left)});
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

    void expression(ExprId id, State &state, bool address = false) {
        if (!id)
            return;
        auto &h = p.expr(id);
        auto &e = tree.exprs[id];
        auto &args = e.args;
        if (h.op == Op::Address) {
            expression(args[0], state, true);
            return;
        }
        if (h.op == Op::Conditional) {
            expression(args[0], state);
            auto other = state;
            expression(args[1], state);
            expression(args[2], other);
            intersect(state, other);
            return;
        }
        if (h.op == Op::Binary && (e.op.text == "&&" || e.op.text == "||")) {
            expression(args[0], state);
            auto other = state;
            guarded(args[0], e.op.text == "&&", [&] { expression(args[1], other); });
            intersect(state, other);
            return;
        }
        if (h.op == Op::Assign) {
            overlap(args[0], args[1]);
            expression(args[0], state, true);
            expression(args[1], state);
            restore(state, a.path(args[0]));
            return;
        }
        if (h.op == Op::SetActive) {
            if (!h.bits)
                restore(state, Path{h.symbol});
            return;
        }
        for (auto arg : args)
            expression(arg, state);
        if ((h.op == Op::Deref || h.arrow) && !address)
            access(args.front(), e.span, state, true);
        if (h.op == Op::Call || h.op == Op::Construct) {
            for (size_t i = 1; i < args.size(); ++i)
                if (a.type(args[i]).pointer()) {
                    if (h.symbol && a.repairs(h.symbol, i - 1 + h.member_call))
                        restore(state, a.pointee(args[i]));
                    else
                        access(args[i], a.site(args[i]), state, false);
                }
            if (h.symbol && p.symbols[h.symbol].foreign && args.size() > 1) {
                auto &name = p.symbols[h.symbol].name;
                if (name == "free" || name == "fclose" || name == "close" || name == "closedir")
                    release(args[1]);
            }
        }
        if (h.op == Op::DropAt) {
            auto place = a.pointee(args[1]);
            if (place)
                state[place] = {args[1], e.span, false, false};
            release(args[1]);
        } else if (h.op == Op::InitAt)
            restore(state, a.pointee(args[1]));
        else if (h.op == Op::VolatileLoad || h.op == Op::VolatileStore)
            access(args[1], e.span, state, true);
        if (h.transfer == Transfer::Relocate) {
            auto place = a.path(id);
            if (place)
                state[place] = {id, e.span, true, h.op == Op::Index};
        }
    }
    void intersect(State &a, const State &b) {
        std::erase_if(a, [&](auto &entry) { return !b.contains(entry.first); });
    }
    template <class F> void guarded(ExprId condition, bool yes, F run) {
        auto &e = tree.exprs[condition];
        auto &h = p.expr(condition);
        if (h.op == Op::Binary && e.op.text == (yes ? "!=" : "==")) {
            auto left = e.args[0], right = e.args[1];
            auto x = a.fingerprint(left), y = a.fingerprint(right);
            auto key = std::minmax(x, y);
            bool added = distinct.emplace(key).second;
            auto is_null = [&](ExprId id) {
                return tree.exprs[id].kind == syntax::Expr::Literal &&
                       tree.exprs[id].op.text == "null";
            };
            auto pointer = is_null(right) ? a.path(left) : is_null(left) ? a.path(right) : Path{};
            bool bound = pointer && nonnull.insert(pointer).second;
            run();
            if (bound)
                nonnull.erase(pointer);
            if (added)
                distinct.erase(key);
        } else if (yes && a.type(condition).pointer()) {
            auto pointer = a.path(condition);
            bool bound = pointer && nonnull.insert(pointer).second;
            run();
            if (bound)
                nonnull.erase(pointer);
        } else
            run();
    }

    void statement(StmtId id, State &state) {
        if (!id)
            return;
        auto &s = tree.statements[id];
        if (s.binding)
            expression(tree.decls[s.binding].value, state);
        if (s.init)
            statement(s.init, state);
        expression(s.expr, state);
        if (s.kind == Stmt::If || s.kind == Stmt::For || s.kind == Stmt::While) {
            auto other = state;
            auto yes = [&] {
                statement(s.body, state);
                for (auto update : s.updates)
                    expression(update, state);
            };
            if (s.expr)
                guarded(s.expr, true, yes);
            else
                yes();
            if (s.otherwise)
                guarded(s.expr, false, [&] { statement(s.otherwise, other); });
            intersect(state, other);
        }
        if (s.kind == Stmt::Switch) {
            State combined;
            for (auto &arm : s.arms) {
                auto branch = state;
                statement(arm.body, branch);
                if (&arm == &s.arms.front())
                    combined = std::move(branch);
                else
                    intersect(combined, branch);
            }
            state = std::move(combined);
        }
        bool skip = false;
        for (auto child : s.statements) {
            auto &stmt = tree.statements[child];
            if (stmt.label)
                state.clear(); // A jump may have supplied different pointer facts.
            else if (skip)
                continue;
            statement(child, state);
            skip = stmt.kind == Stmt::Return || stmt.kind == Stmt::Break ||
                   stmt.kind == Stmt::Continue || stmt.kind == Stmt::Goto;
        }
    }

    void inspect_cleanup(const State &state) {
        for (auto &[where, event] : state) {
            if (!where.root || where.indirect || where.parts.empty())
                continue;
            auto &root = p.symbols[where.root];
            auto name = a.text(event.source);
            if (event.indexed && event.moved && cleanups.contains(where.root) &&
                unique(D::warn_partial_cleanup, event.site)) {
                d.report(D::warn_partial_cleanup, event.site, {root.name, name})
                    .note(D::note_moved, event.site, {name})
                    .note(D::note_cleanup, cleanups.at(where.root), {root.name});
            }
            if (!event.moved && decl.kind == Decl::Drop && root.borrowed() &&
                p.types[a.type(event.source).element].advanced &&
                unique(D::warn_field_drop, event.site)) {
                d.report(D::warn_field_drop, event.site, {name})
                    .note(D::note_cleanup, fn.span, {name});
            }
        }
    }
    void returned_guard(SymbolId result, Span returned, const Symbol &guard, Span cleanup) {
        if (!result || !guard.definition || !p.types[p.symbols[result].type].relocatable)
            return;
        auto init = tree.decls[guard.definition].value;
        if (!init || p.expr(init).op != Op::Construct)
            return;
        for (auto arg : tree.exprs[init].args) {
            if (!a.type(arg).pointer())
                continue;
            auto place = a.pointee(arg);
            if (place.root != result || place.indirect || !unique(D::warn_result_cleanup, cleanup))
                continue;
            auto name = p.symbols[result].name;
            d.report(D::warn_result_cleanup, cleanup, {name})
                .note(D::note_return, returned, {name})
                .note(D::note_cleanup, guard.span, {guard.name});
        }
    }
    void transfers() {
        for (auto &block : body.blocks) {
            SymbolId result;
            Span returned;
            for (auto &op : block.instructions) {
                if (op.code == mir::Code::Relocate) {
                    auto &slot = body.places[op.left];
                    auto &t = p.types[slot.type];
                    if (a.publishes.contains(t.declaration) &&
                        unique(D::warn_self_relocation, op.span))
                        d.report(D::warn_self_relocation, op.span, {t.name})
                            .note(D::note_source, slot.origin);
                }
                if (!op.dest)
                    continue;
                auto sym = body.places[op.dest].symbol;
                if (!sym)
                    continue;
                if (op.code == mir::Code::Deactivate && p.symbols[sym].attrs.result &&
                    !op.flag_only) {
                    result = sym;
                    returned = op.span;
                } else if (op.code == mir::Code::Drop || op.code == mir::Code::GuardedDrop) {
                    cleanups[sym] = op.span;
                    returned_guard(result, returned, p.symbols[sym], op.span);
                }
            }
        }
    }

  public:
    OptionalChecks(Analyzer &a, const mir::Body &body)
        : a(a), p(a.p), tree(a.tree), body(body), fn(p.symbols[body.symbol]),
          decl(p.definition(body.symbol)), d(a.d) {}
    void run() {
        transfers();
        State state;
        statement(decl.body, state);
        inspect_cleanup(state);
    }
};

void Analyzer::optional(const mir::Unit &unit) {
    constexpr D enabled[] = {
        D::warn_dangling,        D::warn_inactive_access, D::warn_null_dereference,
        D::warn_shallow_copy,    D::warn_field_drop,      D::warn_partial_cleanup,
        D::warn_self_relocation, D::warn_result_cleanup,  D::warn_overlap};
    if (!std::any_of(std::begin(enabled), std::end(enabled),
                     [&](auto code) { return d.enabled(code); }))
        return;
    for (auto &body : unit.bodies)
        if (body.symbol)
            OptionalChecks(*this, body).run();
}
} // namespace huc::front::warning

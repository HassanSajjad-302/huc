#include "front/diagnostics/Warnings.h"
#include <algorithm>
#include <deque>

namespace huc::front::warning {
namespace {
using namespace mir;

struct Location {
    PlaceId root;
    std::vector<SymbolId> fields;
    explicit operator bool() const { return bool(root); }
    auto operator<=>(const Location &) const = default;
    bool contains(const Location &child) const {
        return root == child.root && fields.size() <= child.fields.size() &&
               std::equal(fields.begin(), fields.end(), child.fields.begin());
    }
};
struct Evidence {
    const Instruction *origin;
    Location at;
    bool moved;
};

// Only fixed pointer bindings retain a known referent. Handle projections
// once in creation order. Pointer arithmetic and arbitrary aliases stop here.
struct Paths {
    std::vector<Location> storage, points_to;
    std::vector<Evidence> events;
    bool union_copy = false;
    Paths(const Body &body, const Program &p)
        : storage(body.places.size()), points_to(body.places.size()) {
        for (uint32_t n = 0; n < body.places.size(); ++n) {
            PlaceId place{n};
            auto &s = body.places[place];
            if (s.tracked && s.symbol)
                storage[n] = {place};
        }
        for (auto &block : body.blocks)
            for (auto &op : block.instructions) {
                if (!op.dest)
                    continue;
                auto &slot = body.places[op.dest];
                auto &dest = storage[op.dest.index];
                auto &point = points_to[op.dest.index];
                switch (op.code) {
                case Code::Field:
                    if (slot.symbol && storage[op.left.index]) {
                        dest = storage[op.left.index];
                        dest.fields.push_back(slot.symbol);
                    }
                    break;
                case Code::Deref:
                    dest = points_to[op.left.index];
                    break;
                case Code::Address:
                    point = storage[op.left.index];
                    break;
                case Code::Convert:
                case Code::Copy:
                    if (dest && p.types[slot.type].native_union())
                        union_copy = true;
                    if (!slot.symbol || (slot.tracked && !p.symbols[slot.symbol].mut))
                        point = points_to[op.left.index];
                    break;
                case Code::Drop:
                    if (!slot.tracked && dest && p.types[slot.type].advanced)
                        events.push_back({&op, dest, false});
                    break;
                case Code::Relocate:
                    if (auto &src = storage[op.left.index]; src && !body.places[op.left].tracked)
                        events.push_back({&op, src, true});
                    break;
                default:
                    break;
                }
            }
    }
};

// Recognize a destructor which immediately releases a member, possibly
// guarded by an immutable tag set by the selected constructor. Do not
// guess which branch runs if the tag or the receiver is unknown.
SymbolId released_member(const Program &p, SymbolId drop, SymbolId ctor) {
    if (!drop)
        return {};
    auto &fn = p.symbols[drop];
    auto first = [&](StmtId block) -> StmtId {
        if (!block)
            return {};
        auto &s = p.tree.statements[block];
        return s.kind == syntax::Stmt::Block && !s.statements.empty() ? s.statements[0] : StmtId{};
    };
    auto id = first(p.definition(drop).body);
    if (!id)
        return {};
    auto &s = p.tree.statements[id];
    if (s.kind == syntax::Stmt::If) {
        auto &tag = p.expr(s.expr);
        if (!ctor || tag.op != Op::Field || tag.type != bool_type || p.symbols[tag.symbol].mut ||
            p.expr(p.tree.exprs[s.expr].args[0]).symbol != fn.params[0])
            return {};
        id = {};
        for (auto &init : p.symbols[ctor].initializers)
            if (init.field == tag.symbol && init.value && p.expr(init.value).op == Op::Value)
                id = first(p.expr(init.value).bits ? s.body : s.otherwise);
        if (!id)
            return {};
    }
    auto &release = p.tree.statements[id];
    if (release.kind != syntax::Stmt::Expression || p.expr(release.expr).op != Op::DropAt)
        return {};
    auto arg = p.tree.exprs[release.expr].args[1];
    if (p.expr(arg).op != Op::Address)
        return {};
    auto payload = p.tree.exprs[arg].args[0];
    if (p.expr(payload).op != Op::Field || !p.types[p.expr(payload).type].advanced)
        return {};
    auto storage = p.tree.exprs[payload].args[0];
    if (p.expr(storage).op != Op::Field || !p.types[p.expr(storage).type].native_union() ||
        p.expr(p.tree.exprs[storage].args[0]).symbol != fn.params[0])
        return {};
    return p.expr(storage).symbol;
}

// A Basic union copy can never contain a live Advanced member. Keep
// straight-line evidence only, discarding it at calls or possible repairs.
void check_union_copies(const Body &body, const Program &p, const Paths &paths, Diagnostics &d) {
    for (auto &bb : body.blocks) {
        std::map<Location, Span> copies;
        std::map<PlaceId, SymbolId> constructors;
        for (auto &op : bb.instructions) {
            if (op.code == Code::Call) {
                copies.clear();
                constructors.clear();
                if (op.symbol && !p.symbols[op.symbol].foreign && !op.args.empty() &&
                    p.definition(op.symbol).kind == syntax::Decl::Constructor) {
                    auto &object = paths.points_to[op.args[0].index];
                    if (object && object.fields.empty())
                        constructors[object.root] = op.symbol;
                }
                continue;
            }
            if (!op.dest)
                continue;
            auto at = paths.storage[op.dest.index];
            if (!at)
                continue;
            auto type = body.places[op.dest].type;
            if (op.code == Code::Drop && p.types[type].advanced && !copies.empty()) {
                auto where = at;
                if (!at.fields.empty() && p.types[p.symbols[at.fields.back()].owner].native_union())
                    where.fields.pop_back();
                else if (auto field = released_member(p, p.types[type].drop, constructors[at.root]))
                    where.fields.push_back(field);
                auto copy = copies.find(where);
                if (copy != copies.end()) {
                    auto name = p.symbols[body.places[at.root].symbol].name;
                    for (auto field : where.fields)
                        name += "." + p.symbols[field].name;
                    d.report(D::warn_empty_cleanup, op.span, {name})
                        .note(D::note_ended, copy->second, {name})
                        .note(D::note_cleanup, op.span, {name});
                }
                copies.clear();
            }
            if (op.code == Code::Copy || op.code == Code::Relocate || op.code == Code::Live ||
                op.code == Code::Dead || op.code == Code::Drop || op.code == Code::Zero ||
                op.code == Code::Value || op.code == Code::Activate) {
                std::erase_if(copies, [&](auto &entry) {
                    if (op.code == Code::Activate && at == entry.first)
                        return false;
                    return at.contains(entry.first) || entry.first.contains(at);
                });
                if (at.fields.empty() && op.code != Code::Activate)
                    constructors.erase(at.root);
                if (op.code == Code::Copy && p.types[type].native_union())
                    copies[at] = op.span;
            }
        }
    }
}

bool might_repair(const Program &p, SymbolId fn) {
    if (!fn || p.symbols[fn].foreign || !p.symbols[fn].definition)
        return true;
    auto &decl = p.definition(fn);
    if (decl.body && !p.tree.statements[decl.body].statements.empty())
        return true;
    for (auto &init : p.symbols[fn].initializers)
        if (!init.parameter) {
            if (init.value) {
                if (!p.expr(init.value).constant)
                    return true;
            } else if (init.field && p.types[p.symbols[init.field].type].aggregate())
                return true;
        }
    return false;
}
} // namespace

// A cleared flag can coexist with empty storage, and a later flag write
// cannot build a value. Propagate both facts along the SAME control-flow
// paths, independently of the compiler's required use-after-move checks.
void Analyzer::empty_cleanup(const mir::Body &b) {
    if (!d.enabled(D::warn_empty_cleanup))
        return;
    Paths paths(b, p);
    if (paths.union_copy)
        check_union_copies(b, p, paths, d);
    for (auto &event : paths.events) {
        if (old_moves.contains(event.origin->span))
            continue;
        auto &slot = b.places[event.at.root];
        auto &root = p.symbols[slot.symbol];
        if (!p.types[root.type].advanced)
            continue;
        std::string name = root.name;
        for (auto field : event.at.fields)
            name += "." + p.symbols[field].name;
        struct Work {
            BlockId block;
            bool active, empty;
            Span promise;
        };
        std::deque<Work> queue{{BlockId{0}, false, false, {}}};
        std::set<std::tuple<BlockId, bool, bool>> visited;
        while (!queue.empty()) {
            auto [block, active, empty, promise] = queue.front();
            queue.pop_front();
            if (!visited.emplace(block, active, empty).second)
                continue;
            auto &bb = b.blocks[block];
            for (auto &op : bb.instructions) {
                auto loc = op.dest ? paths.storage[op.dest.index] : Location{};
                bool whole = op.dest == event.at.root;
                // The address of a base can coincide with its derived
                // object. A non-dispatched cleanup follows only the fields
                // of the declared type, even when the root path is equal.
                auto covers = [&] {
                    if (!loc.contains(event.at))
                        return false;
                    if (loc.fields.size() == event.at.fields.size())
                        return true;
                    // An enclosing automatic drop never recursively cleans
                    // through unmanaged union storage.
                    if ((op.code == Code::Drop || op.code == Code::GuardedDrop) &&
                        std::any_of(
                            event.at.fields.begin() + loc.fields.size(), event.at.fields.end(),
                            [&](SymbolId f) { return p.types[p.symbols[f].owner].native_union(); }))
                        return false;
                    if (op.slot >= 0)
                        return true;
                    auto child = event.at.fields[loc.fields.size()];
                    return p.types.derived(b.places[op.dest].type, p.symbols[child].owner);
                };
                if (op.code == Code::Drop || op.code == Code::GuardedDrop) {
                    if (op.code == Code::GuardedDrop && whole && !active)
                        continue;
                    auto &t = p.types[b.places[op.dest].type];
                    bool may_refill = t.drop && might_repair(p, t.drop);
                    if (empty && loc.fields.size() < event.at.fields.size() && may_refill)
                        empty = false;
                    if (empty && covers() &&
                        seen.emplace(D::warn_empty_cleanup, event.origin->span).second) {
                        auto &diag = d.report(D::warn_empty_cleanup, op.span, {name});
                        diag.note(event.moved ? D::note_moved : D::note_ended, event.origin->span,
                                  {name});
                        if (promise)
                            diag.note(D::note_active_flag, promise, {root.name});
                        diag.note(D::note_cleanup, op.span, {name});
                    }
                    if (whole)
                        active = false;
                    if (covers() || may_refill)
                        empty = false;
                } else if (op.code == Code::Activate) {
                    if (whole)
                        active = true;
                    if (covers()) {
                        if (op.flag_only)
                            promise = op.span;
                        else {
                            empty = false;
                            promise = {};
                        }
                    }
                } else if (op.code == Code::Call) {
                    if (empty && (op.slot >= 0 || might_repair(p, op.symbol)))
                        empty = false;
                } else if ((op.code == Code::Dead || op.code == Code::Live) && whole) {
                    active = empty = false;
                    promise = {};
                } else if ((op.code == Code::Deactivate && whole) ||
                           (op.code == Code::Relocate && op.left == event.at.root))
                    active = false;
                if (&op == event.origin) {
                    empty = true;
                    promise = {};
                }
            }
            bb.end.each_successor([&](mir::BlockId successor) {
                queue.push_back({successor, active, empty, promise});
            });
        }
    }
}
} // namespace huc::front::warning

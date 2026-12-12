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
                    if (loc.fields.size() == event.at.fields.size() || op.slot >= 0)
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
            for (auto successor : {bb.end.yes, bb.end.no})
                if (successor)
                    queue.push_back({successor, active, empty, promise});
        }
    }
}
} // namespace huc::front::warning

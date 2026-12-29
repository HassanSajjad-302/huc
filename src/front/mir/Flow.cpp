#include "huc/front/Mir.h"
#include <algorithm>
#include <deque>
#include <set>

namespace huc::mir {
BlockId Terminator::selected(uint64_t value) const {
    if (kind == End::Branch)
        return value ? yes : no;
    for (auto &arm : arms)
        if (std::ranges::find(arm.values, value) != arm.values.end())
            return arm.target;
    return yes;
}

namespace {
using States = std::vector<State>;

// A child has no state on a path where its parent is absent. On all
// other paths its two bits describe just that child's cleanup.
void reset(const Body &body, States &state, PlaceId place, State value) {
    if (!place || !body.places[place].tracked)
        return;
    state[place.index] = value;
    if (auto it = body.parts.find(place); it != body.parts.end())
        for (auto [_, child] : it->second)
            reset(body, state, child, value == State::Active ? value : State::Absent);
}

void effect(const Body &body, const Instruction &op, States &state) {
    auto set = [&](PlaceId place, State value) { reset(body, state, place, value); };
    switch (op.code) {
    case Code::Activate:
        set(op.dest, State::Active);
        break;
    case Code::Relocate:
        set(op.left, State::Inactive);
        break;
    case Code::SetActive:
        set(op.dest, op.bits ? State::Active : State::Inactive);
        break;
    case Code::Dead:
    case Code::Live:
    case Code::DropIfActive:
    case Code::Drop:
    case Code::Deactivate:
        set(op.dest, State::Inactive);
        break;
    default:
        break;
    }
}

void solve(Body &body) {
    auto first = BlockId{0};
    auto &entry = body.blocks[first];
    entry.incoming.assign(body.places.size(), State::Absent);
    for (uint32_t i = 0; i < body.places.size(); ++i) {
        PlaceId id{i};
        auto &place = body.places[id];
        if (!place.parent && place.tracked)
            reset(body, entry.incoming, id, State::Inactive);
    }
    entry.reachable = true;
    std::deque<BlockId> work{first};
    while (!work.empty()) {
        auto &block = body.blocks[work.front()];
        work.pop_front();
        States state = block.incoming;
        for (auto &op : block.instructions)
            effect(body, op, state);
        block.end.each_successor([&](BlockId target) {
            auto &succ = body.blocks[target];
            bool changed = !succ.reachable;
            if (!succ.reachable) {
                succ.incoming = state;
                succ.reachable = true;
            } else {
                for (size_t i = 0; i < state.size(); ++i) {
                    auto merged = State(unsigned(state[i]) | unsigned(succ.incoming[i]));
                    if (merged != succ.incoming[i]) {
                        succ.incoming[i] = merged;
                        changed = true;
                    }
                }
            }
            if (changed)
                work.push_back(target);
        });
    }
}
// Only search for an explanation after the fixed point is known. Walk
// backwards from this use, stopping at a fresh initialization on each
// path. A move in a later, unrelated arm must never be cited.
const Instruction *cause(const Body &body, const Block &start, const Instruction &use, PlaceId slot,
                         Span &branch) {
    struct Step {
        const Block *block;
        size_t end;
    };
    std::deque<Step> work{{&start, static_cast<size_t>(&use - start.instructions.data())}};
    std::map<const Block *, std::vector<const Block *>> predecessors;
    for (auto &b : body.blocks)
        if (b.reachable)
            b.end.each_successor(
                [&](BlockId next) { predecessors[&body.blocks[next]].push_back(&b); });
    if (start.incoming[slot.index] == State::MaybeActive) {
        std::deque<const Block *> pending{&start};
        std::set<const Block *> checked;
        while (!pending.empty() && !branch) {
            auto *block = pending.front();
            pending.pop_front();
            if (!checked.insert(block).second)
                continue;
            for (auto *pred : predecessors[block]) {
                if (pred->end.kind == End::Branch || pred->end.kind == End::Switch) {
                    branch = body.places[pred->end.condition].origin;
                    break;
                }
                pending.push_back(pred);
            }
        }
    }
    std::set<const Block *> visited;
    while (!work.empty()) {
        auto [block, end] = work.front();
        work.pop_front();
        bool stop = false;
        while (end) {
            auto &op = block->instructions[--end];
            if (op.code == Code::Relocate && op.left == slot)
                return &op;
            if (op.dest != slot) {
                // Rebuilding an ancestor starts a fresh lifetime for every
                // field. Do not attribute a later error to its former value.
                if (op.code == Code::Activate || op.code == Code::SetActive ||
                    op.code == Code::Live) {
                    for (auto parent = body.places[slot].parent; parent;
                         parent = body.places[parent].parent)
                        if (op.dest == parent)
                            stop = true;
                    if (stop)
                        break;
                }
                continue;
            }
            if (op.code == Code::Drop || op.code == Code::DropIfActive ||
                (op.code == Code::SetActive && !op.bits))
                return &op;
            if (op.code == Code::Activate || op.code == Code::Live || op.code == Code::SetActive) {
                stop = true;
                break;
            }
        }
        if (stop)
            continue;
        for (auto *pred : predecessors[block])
            if (visited.insert(pred).second) {
                work.push_back({pred, pred->instructions.size()});
            }
    }
    return nullptr;
}
// Inactive descendants are immaterial to a skipped cleanup. Once a
// user destructor would run, its entire receiver has to be present.
PlaceId missing(const Body &body, const States &state, PlaceId parent) {
    auto parts = body.parts.find(parent);
    if (parts == body.parts.end())
        return {};
    for (auto [_, child] : parts->second) {
        if (!body.places[child].tracked)
            continue;
        if (state[child.index] != State::Active)
            return child;
        if (auto deeper = missing(body, state, child))
            return deeper;
    }
    return {};
}
PlaceId incomplete_drop(const Body &body, const Program &p, const States &state, PlaceId parent) {
    if (state[parent.index] == State::Inactive)
        return {};
    auto parts = body.parts.find(parent);
    if (parts == body.parts.end())
        return {};
    if (p.types[body.places[parent].type].drop)
        return missing(body, state, parent) ? parent : PlaceId{};
    for (auto [_, child] : parts->second)
        if (body.places[child].tracked)
            if (auto bad = incomplete_drop(body, p, state, child))
                return bad;
    return {};
}
} // namespace

bool check(Body &body, const Program &p, Diagnostics &diags) {
    solve(body);
    std::multimap<PlaceId, Span> conflicts;
    std::set<std::pair<PlaceId, Span>> invalid_stores;
    for (auto &bb : body.blocks)
        if (bb.reachable)
            for (auto &op : bb.instructions) {
                if (op.code == Code::Conflict)
                    conflicts.emplace(op.dest, op.span);
            }
    auto reported = [&](const Instruction &use) {
        auto root = use.dest;
        while (body.places[root].parent)
            root = body.places[root].parent;
        auto [first, last] = conflicts.equal_range(root);
        for (; first != last; ++first) {
            auto site = first->second;
            if (site.file == use.span.file && site.begin <= use.span.begin &&
                site.end >= use.span.end)
                return true;
        }
        return false;
    };
    for (auto &bb : body.blocks) {
        if (!bb.reachable)
            continue;
        States state = bb.incoming;
        for (auto &op : bb.instructions) {
            if (op.dest && body.places[op.dest].tracked) {
                auto &slot = body.places[op.dest];
                auto status = state[op.dest.index];
                auto reason = [&](Diagnostic &diag, PlaceId failed) {
                    auto n = body.name(p, failed);
                    Span branch;
                    if (auto *origin = cause(body, bb, op, failed, branch))
                        diag.note(origin->code == Code::Relocate ? D::note_moved : D::note_ended,
                                  origin->span, {n});
                    auto &place = body.places[failed];
                    if (state[failed.index] == State::MaybeActive)
                        diag.note(D::note_branch, branch ? branch : place.origin, {n});
                    else if (place.symbol)
                        diag.note(D::note_declaration, p.symbols[place.symbol].span, {n});
                };
                auto describe = [&](PlaceId id) {
                    return state[id.index] == State::Inactive ? "Inactive" : "MaybeActive";
                };
                if ((op.code == Code::Use || op.code == Code::Observe || op.code == Code::Select) &&
                    !reported(op)) {
                    if (status != State::Active)
                        reason(diags.report(D::err_inactive_root, op.span,
                                            {op.text, body.name(p, op.dest), describe(op.dest)}),
                               op.dest);
                    else if (op.code != Code::Select)
                        if (auto child = missing(body, state, op.dest))
                            reason(diags.report(D::err_partial_object, op.span,
                                                {op.text, body.name(p, op.dest),
                                                 body.name(p, child), describe(child)}),
                                   child);
                }
                if (op.code == Code::DropIfActive) {
                    if (auto receiver = incomplete_drop(body, p, state, op.dest)) {
                        auto child = missing(body, state, receiver);
                        auto &type = p.types[body.places[receiver].type];
                        reason(
                            diags.report(D::err_partial_object, op.span,
                                         {"run " + type.name + ".drop on", body.name(p, receiver),
                                          body.name(p, child), describe(child)}),
                            child);
                    }
                }
                if (op.code == Code::CheckOwner && status != State::Active)
                    reason(diags.report(D::err_destination_root, op.span,
                                        {body.name(p, op.dest), op.text}),
                           op.dest);
                // A Basic RHS can itself assign to the fixed destination.
                // Check both boundaries and report a store only once.
                if ((op.code == Code::BeginStore || op.code == Code::Activate) && slot.fixed_once &&
                    status != State::Inactive && invalid_stores.emplace(op.dest, op.span).second)
                    diags.report(D::err_fixed_reinit, op.span, {body.name(p, op.dest)})
                        .note(D::note_source, slot.origin);
                if (op.code == Code::Conflict)
                    diags
                        .report(op.bits ? D::err_receiver_moved : D::err_argument_address, op.span,
                                {op.text})
                        .note(D::note_moved, op.related, {op.text});
            }
            if (diags.stopped())
                return false;
            effect(body, op, state);
        }
        if (bb.end.kind == End::Fallthrough) {
            auto &f = p.symbols[body.symbol];
            diags.report(D::err_fallthrough, bb.end.span,
                         {f.name, p.types[f.type].signature.result == front::never_type
                                      ? "terminating"
                                      : "returning a value"});
            return false;
        }
    }
    body.stage = Stage::Checked;
    return true;
}

namespace {
// Emit a normal destructor call whenever possible. Only partial objects
// need a sequence of individual drops. Guard a child by every enclosing
// conditional owner, including when that child is always live within it.
void cleanup(Body &body, const Program &p, const States &state, PlaceId id, Span site,
             std::vector<Instruction> &out, std::vector<PlaceId> &guards) {
    auto &slot = body.places[id];
    auto status = slot.tracked ? state[id.index] : State::Active;
    if (status == State::Inactive || !p.types[slot.type].advanced) {
        out.push_back({Code::Deactivate, site, id});
        return;
    }
    if (status == State::MaybeActive)
        guards.push_back(id);
    if (!missing(body, state, id)) {
        auto &op = out.emplace_back(
            Instruction{guards.empty() ? Code::Drop : Code::GuardedDrop, site, id});
        op.guards = guards;
        for (auto guard : guards)
            body.places[guard].flag = true;
    } else {
        auto &type = p.types[slot.type];
        for (auto it = type.fields.rbegin(); it != type.fields.rend(); ++it)
            if (p.types[p.symbols[*it].type].advanced)
                cleanup(body, p, state, body.part(p, id, *it, site), site, out, guards);
        if (type.base && p.types[type.base].advanced)
            cleanup(body, p, state, body.part(p, id, {}, site), site, out, guards);
        out.push_back({Code::EndParts, site, id});
    }
    if (status == State::MaybeActive)
        guards.pop_back();
}
} // namespace

void elaborate(Body &body, const Program &p) {
    std::vector<PlaceId> guards;
    for (uint32_t i = 0; i < body.blocks.size(); ++i) {
        auto &block = body.blocks[BlockId{i}];
        if (!block.reachable) {
            block.instructions.clear();
            block.end = {End::Unreachable, block.end.span};
            continue;
        }
        auto state = std::move(block.incoming);
        auto built = std::move(block.instructions);
        for (auto &op : built) {
            if (op.code == Code::DropIfActive)
                cleanup(body, p, state, op.dest, op.span, block.instructions, guards);
            effect(body, op, state);
            if (op.code == Code::DropIfActive || op.code == Code::BeginStore ||
                op.code == Code::CheckOwner || op.code == Code::Conflict)
                continue;
            if (op.code == Code::SetActive) {
                op.flag_only = true;
                op.code = op.bits ? Code::Activate : Code::Deactivate;
            }
            block.instructions.push_back(std::move(op));
        }
    }
    body.stage = Stage::Final;
}
} // namespace huc::mir

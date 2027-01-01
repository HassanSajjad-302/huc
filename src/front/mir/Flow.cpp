#include "front/mir/StateIndex.h"
#include <algorithm>
#include <deque>
#include <optional>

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
using States = StateIndex::Row<State>;

// A child has no cleanup state on a path where its parent is absent.
State child_state(State value) {
    return value == State::Active ? value : State::Absent;
}

struct Change {
    PlaceId place;
    State state{};
};

Change change(const Instruction &op) {
    switch (op.code) {
    case Code::Activate:
        return {op.dest, State::Active};
    case Code::Relocate:
        return {op.left, State::Inactive};
    case Code::SetActive:
        return {op.dest, op.bits ? State::Active : State::Inactive};
    case Code::Dead:
    case Code::Live:
    case Code::DropIfActive:
    case Code::Drop:
    case Code::Deactivate:
        return {op.dest, State::Inactive};
    default:
        return {};
    }
}

void reset(const Body &body, States state, PlaceId place, State value) {
    if (!place || !body.places[place].tracked)
        return;
    state[place] = value;
    if (auto it = body.parts.find(place); it != body.parts.end())
        for (auto [_, child] : it->second)
            reset(body, state, child, child_state(value));
}

void effect(const Body &body, const Instruction &op, States state) {
    auto [place, value] = change(op);
    reset(body, state, place, value);
}

void solve(Body &body, const StateIndex &index) {
    auto first = BlockId{0};
    auto &entry = body.blocks[first];
    entry.incoming.assign(index.size(), State::Absent);
    auto initial = index.row(entry.incoming);
    for (auto id : index.places())
        if (!body.places[id].parent)
            initial[id] = State::Inactive;
    entry.reachable = true;
    std::deque<BlockId> work{first};
    while (!work.empty()) {
        auto &block = body.blocks[work.front()];
        work.pop_front();
        auto state = block.incoming;
        for (auto &op : block.instructions)
            effect(body, op, index.row(state));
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

struct Evidence {
    const Instruction *origin = nullptr;
    Span branch;

    void note(Diagnostic &diag, const std::string &name) const {
        if (!origin)
            return;
        switch (origin->code) {
        case Code::Relocate:
            diag.note(D::note_moved, origin->span, {name});
            break;
        case Code::SetActive:
            diag.note(D::note_active_flag, origin->span, {name});
            break;
        case Code::Drop:
        case Code::DropIfActive:
            diag.note(D::note_ended, origin->span, {name});
            break;
        default:
            break;
        }
    }
};

// Only on error, replay one place from entry without merging paths. Keep
// one visit per (block, state), so even a loop has at most three visits
// per block. A later, unrelated condition should never get the blame.
Evidence explain(const Body &body, const Instruction &use, PlaceId slot, bool conditional) {
    struct Visit {
        BlockId block;
        State state;
        const Instruction *origin;
        size_t parent;
    };
    std::vector<bool> ancestor(body.places.size());
    for (auto p = body.places[slot].parent; p; p = body.places[p].parent)
        ancestor[p.index] = true;

    std::vector<Visit> visits;
    std::vector<unsigned char> seen(body.blocks.size());
    auto enqueue = [&](BlockId block, State state, const Instruction *origin, size_t parent) {
        auto bit = 1u << unsigned(state);
        if (!(seen[block.index] & bit)) {
            seen[block.index] |= bit;
            visits.push_back({block, state, origin, parent});
        }
    };
    enqueue(BlockId{0}, body.places[slot].parent ? State::Absent : State::Inactive, nullptr, 0);

    Evidence result;
    std::optional<size_t> active, inactive;
    for (size_t i = 0; i < visits.size(); ++i) {
        auto visit = visits[i];
        auto &block = body.blocks[visit.block];
        for (auto &op : block.instructions) {
            if (&op == &use) {
                if (visit.state == State::Inactive && !inactive) {
                    inactive = i;
                    result.origin = visit.origin;
                } else if (visit.state == State::Active && !active)
                    active = i;
                if (inactive && (!conditional || active))
                    break;
            }
            auto [place, value] = change(op);
            if (!place || !body.places[place].tracked)
                continue;
            if (place == slot) {
                if (op.code == Code::DropIfActive && visit.state == State::Inactive)
                    continue;
                visit.state = value;
                visit.origin = &op;
            } else if (ancestor[place.index]) {
                visit.state = child_state(value);
                visit.origin = nullptr;
            }
        }
        if (inactive && (!conditional || active))
            break;
        block.end.each_successor(
            [&](BlockId next) { enqueue(next, visit.state, visit.origin, i); });
    }
    if (!active || !inactive)
        return result;

    // Parents precede their children. Find the last shared visit.
    auto a = *active, b = *inactive;
    while (a != b) {
        auto &later = a > b ? a : b;
        later = visits[later].parent;
    }
    auto end = [&](size_t i) -> const Terminator & { return body.blocks[visits[i].block].end; };
    if (a != *active && a != *inactive) {
        // The two paths took different successors of the same branch.
        result.branch = body.places[end(a).condition].origin;
        return result;
    }

    // The shorter path is a prefix of the longer one. Walk the loop
    // backwards. Prefer the condition leading to the state change, then
    // the first condition after it, then the jump that repeats the use.
    auto later = std::max(*active, *inactive);
    auto state = visits[later].state;
    result.branch = end(visits[later].parent).span;
    bool changed = false;
    while (later != a) {
        later = visits[later].parent;
        if (auto condition = end(later).condition) {
            result.branch = body.places[condition].origin;
            if (changed)
                break;
        }
        changed |= visits[later].state != state;
    }
    return result;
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
        if (state[child] != State::Active)
            return child;
        if (auto deeper = missing(body, state, child))
            return deeper;
    }
    return {};
}
PlaceId incomplete_drop(const Body &body, const Program &p, const States &state, PlaceId parent) {
    if (state[parent] == State::Inactive)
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
    StateIndex index(body);
    solve(body, index);
    std::multimap<PlaceId, Span> conflicts;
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
        auto values = bb.incoming;
        auto state = index.row(values);
        for (auto &op : bb.instructions) {
            if (op.dest && body.places[op.dest].tracked) {
                auto &slot = body.places[op.dest];
                auto status = state[op.dest];
                auto reason = [&](Diagnostic &diag, PlaceId failed) {
                    auto n = body.name(p, failed);
                    bool conditional = state[failed] == State::MaybeActive;
                    auto evidence = explain(body, op, failed, conditional);
                    evidence.note(diag, n);
                    auto &place = body.places[failed];
                    if (conditional)
                        diag.note(D::note_branch, evidence.branch ? evidence.branch : place.origin,
                                  {n});
                    else if (place.symbol)
                        diag.note(D::note_declaration, p.symbols[place.symbol].span, {n});
                };
                auto describe = [&](PlaceId id) {
                    return state[id] == State::Inactive ? "Inactive" : "MaybeActive";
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
                // Check both boundaries. The first error stops the pass.
                if ((op.code == Code::BeginStore || op.code == Code::Activate) && slot.fixed_once &&
                    status != State::Inactive)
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
    auto status = slot.tracked ? state[id] : State::Active;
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

static Scalar scalar_in(const Body &body, PlaceId id, const Program &p) {
    auto &place = body.places[id];
    auto &type = p.types[place.type];
    bool number = type.numeric() || type.kind == front::Kind::Bool ||
                  type.kind == front::Kind::Enum || type.slot();
    bool pointer = !number && (type.pointer() || type.callable());
    if (!pointer && !number)
        return {};
    bool own = place.storage == Storage::Local || place.storage == Storage::Parameter ||
               place.storage == Storage::Temporary || place.storage == Storage::Argument ||
               id == body.result;
    NumberFormat format{number ? unsigned(type.size * 8) : 0, type.is_signed,
                        type.kind == front::Kind::Float};
    return {format, pointer, own && !place.parent && !place.bit_width && !place.is_volatile};
}

void elaborate(Body &body, const Program &p) {
    StateIndex index(body);
    std::vector<PlaceId> guards;
    for (uint32_t i = 0; i < body.blocks.size(); ++i) {
        auto &block = body.blocks[BlockId{i}];
        if (!block.reachable) {
            block.instructions.clear();
            block.end = {End::Unreachable, block.end.span};
            continue;
        }
        auto values = std::move(block.incoming);
        auto state = index.row(values);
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
    for (uint32_t i = 0; i < body.places.size(); ++i)
        body.scalars.push_back(scalar_in(body, PlaceId{i}, p));
    body.stage = Stage::Final;
}
} // namespace huc::mir

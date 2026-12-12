#include "huc/front/Mir.h"
#include <algorithm>
#include <deque>
#include <set>

namespace huc::mir {
namespace {
using States = std::vector<State>;

void effect(const Body &body, const Instruction &op, States &state) {
    auto set = [&](PlaceId place, State value) {
        if (place && body.places[place].tracked)
            state[place.index] = value;
    };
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
    entry.incoming.assign(body.places.size(), State::Inactive);
    entry.reachable = true;
    std::deque<BlockId> work{first};
    while (!work.empty()) {
        auto &block = body.blocks[work.front()];
        work.pop_front();
        States state = block.incoming;
        for (auto &op : block.instructions)
            effect(body, op, state);
        for (auto target : {block.end.yes, block.end.no})
            if (target) {
                auto &succ = body.blocks[target];
                bool changed = !succ.reachable;
                if (!succ.reachable) {
                    succ.incoming = state;
                    succ.reachable = true;
                } else {
                    for (size_t i = 0; i < state.size(); ++i) {
                        if (state[i] != succ.incoming[i] &&
                            succ.incoming[i] != State::MaybeActive) {
                            succ.incoming[i] = State::MaybeActive;
                            changed = true;
                        }
                    }
                }
                if (changed)
                    work.push_back(target);
            }
    }
}
// Only search for an explanation after the fixed point is known. Walk
// backwards from this use, stopping at a fresh initialization on each
// path. A move in a later, unrelated arm must never be cited.
const Instruction *cause(const Body &body, const Block &start, const Instruction &use,
                         Span &branch) {
    struct Step {
        const Block *block;
        size_t end;
    };
    std::deque<Step> work{{&start, static_cast<size_t>(&use - start.instructions.data())}};
    std::map<const Block *, std::vector<const Block *>> predecessors;
    for (auto &b : body.blocks)
        if (b.reachable)
            for (auto next : {b.end.yes, b.end.no})
                if (next)
                    predecessors[&body.blocks[next]].push_back(&b);
    if (start.incoming[use.dest.index] == State::MaybeActive) {
        std::deque<const Block *> pending{&start};
        std::set<const Block *> checked;
        while (!pending.empty() && !branch) {
            auto *block = pending.front();
            pending.pop_front();
            if (!checked.insert(block).second)
                continue;
            for (auto *pred : predecessors[block]) {
                if (pred->end.kind == End::Branch) {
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
            if (op.code == Code::Relocate && op.left == use.dest)
                return &op;
            if (op.dest != use.dest)
                continue;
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
std::string name(const Program &p, const Place &place) {
    return place.symbol ? p.symbols[place.symbol].name : "temporary";
}
} // namespace

bool check(Body &body, const Program &p, Diagnostics &diags) {
    auto before = diags.error_count();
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
        auto [first, last] = conflicts.equal_range(use.dest);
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
            if (op.related && (op.code == Code::Drop || op.code == Code::DropIfActive) &&
                (op.code == Code::Drop || state[op.dest.index] != State::Inactive)) {
                diags
                    .report(D::err_unsupported, op.related,
                            {"base conversion replacing a live Advanced value",
                             "HUC0 sections 4.10.8 and 6.3"})
                    .explain("use a named temporary to complete the conversion before replacement");
            }
            if (op.dest && body.places[op.dest].tracked) {
                auto &slot = body.places[op.dest];
                auto status = state[op.dest.index];
                auto reason = [&](Diagnostic &diag) {
                    auto n = name(p, slot);
                    Span branch;
                    if (auto *origin = cause(body, bb, op, branch))
                        diag.note(origin->code == Code::Relocate ? D::note_moved : D::note_ended,
                                  origin->span, {n});
                    if (status == State::MaybeActive)
                        diag.note(D::note_branch, branch ? branch : slot.origin, {n});
                    else if (slot.symbol)
                        diag.note(D::note_declaration, slot.origin, {n});
                };
                if (op.code == Code::Use && status != State::Active && !reported(op)) {
                    reason(diags.report(D::err_inactive_root, op.span,
                                        {op.text, name(p, slot),
                                         status == State::Inactive ? "Inactive" : "MaybeActive"}));
                }
                if (op.code == Code::CheckOwner && status != State::Active)
                    reason(
                        diags.report(D::err_destination_root, op.span, {name(p, slot), op.text}));
                // A Basic RHS can itself assign to the fixed destination.
                // Check both boundaries and report a store only once.
                if ((op.code == Code::BeginStore || op.code == Code::Activate) && slot.fixed_once &&
                    status != State::Inactive && invalid_stores.emplace(op.dest, op.span).second)
                    diags.report(D::err_fixed_reinit, op.span, {name(p, slot)})
                        .note(D::note_source, slot.origin);
                if (op.code == Code::Conflict)
                    diags
                        .report(op.bits ? D::err_receiver_moved : D::err_argument_address, op.span,
                                {name(p, slot)})
                        .note(D::note_moved, op.related, {name(p, slot)});
            }
            effect(body, op, state);
        }
        if (bb.end.kind == End::Fallthrough) {
            auto &f = p.symbols[body.symbol];
            diags.report(D::err_fallthrough, bb.end.span,
                         {f.name, p.types[f.type].signature.result == front::never_type
                                      ? "terminating"
                                      : "returning a value"});
        }
    }
    body.stage = Stage::Checked;
    return before == diags.error_count();
}

void elaborate(Body &body, const Program &p) {
    for (uint32_t i = 0; i < body.blocks.size(); ++i) {
        auto &block = body.blocks[BlockId{i}];
        if (!block.reachable) {
            block.instructions.clear();
            block.end = {End::Unreachable, block.end.span};
            continue;
        }
        auto state = std::move(block.incoming);
        for (auto &op : block.instructions) {
            if (op.code == Code::DropIfActive) {
                auto &slot = body.places[op.dest];
                auto status = state[op.dest.index];
                if (!p.types[slot.type].advanced || status == State::Inactive)
                    op.code = Code::Deactivate;
                else if (status == State::Active)
                    op.code = Code::Drop;
                else {
                    slot.flag = true;
                    op.code = Code::GuardedDrop;
                }
                state[op.dest.index] = State::Inactive;
            } else {
                if (op.code == Code::SetActive) {
                    op.flag_only = true;
                    op.code = op.bits ? Code::Activate : Code::Deactivate;
                }
                effect(body, op, state);
            }
        }
        std::erase_if(block.instructions, [](auto &op) {
            return op.code == Code::BeginStore || op.code == Code::CheckOwner ||
                   op.code == Code::Conflict;
        });
    }
    body.stage = Stage::Final;
}
} // namespace huc::mir

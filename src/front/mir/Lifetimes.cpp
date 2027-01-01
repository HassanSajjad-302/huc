#include "front/sema/Constants.h"
#include "huc/front/Mir.h"
#include <algorithm>
#include <array>
#include <bit>
#include <llvm/ADT/SmallVector.h>
#include <map>
#include <numeric>
#include <set>
#include <span>
#include <tuple>
#include <unordered_map>

// Check actual lifetime boundaries in final MIR. This pass never changes
// the body or consults the cleanup solver's incoming states.
//
// An address has a known part and a sum of unknown values with coefficients.
// Thus `p + 1 - 1` is `p`, and `xs[i]` is `xs[1]` after `i = 1;`. Keep facts
// about array and union membership separate from address equality. From each
// use, walk back to an end or a possible repair on every relevant path.
namespace huc::mir {
namespace {
// A block is named by its place in reverse postorder. Zero comes before
// the first operation of a block.
struct Position {
    uint32_t block = 0, op = 0;
    auto operator<=>(const Position &) const = default;
};
struct Number {
    uint32_t unknown = 0; // Which sum of unknown values. Zero is the empty one.
    PlaceId root;         // An address inside this variable.
    uint64_t known = 0;
    PlaceId array;       // An element of this inline array.
    PlaceId member;      // Inside this member of a native union.
    uint32_t layout = 0; // Separate proof for typed steps, never part of identity.
    bool operator==(const Number &o) const { return unknown == o.unknown && known == o.known; }
};
struct Slot {
    [[no_unique_address]] Number at; // Allow type to use the tail padding.
    TypeId type;
    bool operator==(const Slot &) const = default;
};

bool constructor(const Program &p, const Instruction &op) {
    return op.code == Code::Call && op.symbol && p.symbols[op.symbol].owner &&
           p.symbols[op.symbol].declaration &&
           p.tree.decls[p.symbols[op.symbol].declaration].kind == syntax::Decl::Constructor;
}
// Whether this call needs a receiver that is there already.
bool calls_method(const Program &p, const Instruction &op) {
    return op.symbol && p.symbols[op.symbol].borrowed() && !constructor(p, op);
}

class Lifetimes {
    const Body &body;
    const Program &p;
    const Sources &sources;
    Diagnostics &d;
    std::stop_token cancel;
    front::constant::Evaluator constants;

    std::vector<BlockId> order;
    std::vector<uint32_t> subtree_end; // Exclusive end of each DFS subtree in reverse postorder.
    std::vector<std::vector<uint32_t>> previous, next;
    std::vector<std::vector<uint32_t>> loops; // The blocks of the loop that starts here.
    enum ValueKind : uint8_t { Other, TemporaryInteger, Numbered };
    struct PlaceInfo {
        Slot slot;    // Address and type of the storage.
        Slot value;   // Contents. For a pointer this is also its pointee slot.
        PlaceId from; // The base of a dereference or union member.
        bool once, written = false, watched;
        ValueKind kind = Other;
        uint32_t dead_until = 0; // End of a DFS subtree reached through Dead.
    };
    std::vector<PlaceInfo> info;
    std::vector<Number> made; // What an operation stored elsewhere.
    // Each unknown value is a sum of its own. It has a name if it can come up
    // again: storage and its last change, or an operation with the types and
    // values of its operands. Equal sums have the same index.
    struct Term {
        uint32_t value;
        uint64_t factor;
    };
    struct Sum {
        uint32_t first, count; // Sorted terms in a shared array.
        Position since;        // The last read or call that it depends on.
    };
    using Name = std::vector<uint64_t>;
    enum Kind { Changed, Operation, Several, Long };
    std::vector<Sum> sums{1};
    std::vector<Term> coefficients;
    std::span<const Term> terms(uint32_t id) const {
        auto &s = sums[id];
        return std::span(coefficients).subspan(s.first, s.count);
    }
    // A typed array step, even with a wrapped index, moves by some integer
    // multiple of the element size. Keep the residue of field selections
    // separately. An integer cast discards this layout information.
    struct Layout {
        uint32_t anchor;
        uint64_t start, stride, offset;
        bool operator==(const Layout &) const = default;
    };
    std::vector<Layout> layouts{{}};
    void project(Number &n, uint64_t stride, uint64_t offset = 0) {
        if (!stride && !n.layout)
            return;
        auto shape = n.layout ? layouts[n.layout] : Layout{n.unknown, n.known, stride, 0};
        if (stride)
            shape.stride = std::gcd(shape.stride, stride);
        // A power of two is visible in the address itself, except that
        // an inline array can be a level inside an unrelated outer stride.
        if (!shape.stride || (!n.array && std::has_single_bit(shape.stride))) {
            n.layout = 0;
            return;
        }
        shape.offset %= shape.stride;
        offset %= shape.stride;
        auto room = shape.stride - shape.offset;
        shape.offset = offset < room ? shape.offset + offset : offset - room;
        n.layout = layouts.size();
        layouts.push_back(shape);
    }
    // Two inline arrays at the same offset in corresponding outer elements
    // are either identical or disjoint. In the former case the inner stride
    // applies afresh, even if it does not divide the outer stride.
    bool same_origin(const Number &a, const Number &b, const Slot &stable) const {
        auto &x = layouts[a.layout], &y = layouts[b.layout];
        // A term can cancel out of an address while remaining in its
        // layout origin. It may already mean a different loop iteration.
        if (x.anchor == y.anchor && x.start == y.start &&
            std::ranges::all_of(terms(x.anchor), [&](Term t) {
                return sums[t.value].since == Position{} ||
                       std::ranges::find(terms(stable.at.unknown), t.value, &Term::value) !=
                           terms(stable.at.unknown).end();
            }))
            return true;
        if (!a.array || !b.array)
            return false;
        auto &left = slot(a.array), &right = slot(b.array);
        if (left.type != right.type)
            return false;
        auto size = p.types[left.type].size;
        // If the outer stride is a power of two, the address alone can
        // show that the starts are equal or at least one array apart.
        auto step = steps_between(left.at.unknown, right.at.unknown, &stable);
        if (step >= size && !((right.at.known - left.at.known) & (step - 1)))
            return true;
        if (!left.at.layout || !right.at.layout)
            return false;
        auto &u = layouts[left.at.layout], &v = layouts[right.at.layout];
        return u.stride == v.stride && u.offset == v.offset && size <= u.stride - u.offset &&
               same_origin(left.at, right.at, stable);
    }
    bool separate_fields(const Slot &a, const Slot &b, const Slot *valid) const {
        if (!a.at.layout || !b.at.layout || !same_origin(a.at, b.at, valid ? *valid : b))
            return false;
        const auto &x = layouts[a.at.layout], &y = layouts[b.at.layout];
        uint64_t stride = std::gcd(x.stride, y.stride);
        auto left = x.offset % stride, right = y.offset % stride;
        auto delta = left <= right ? right - left : stride - (left - right);
        return delta >= p.types[a.type].size && stride - delta >= p.types[b.type].size;
    }
    std::map<Name, uint32_t> names;
    struct Range {
        uint32_t unknown;
        uint64_t begin, end; // Inclusive unsigned byte offsets.
        auto operator<=>(const Range &) const = default;
    };
    std::vector<Range> ended; // Where a lifetime ends anywhere, in order and apart.
    struct Exposure {
        std::vector<Position> pending;
        std::vector<uint32_t> first;
    };
    std::map<PlaceId, Exposure> escapes;
    // What each operation does. The walks ask for it again and again.
    struct Fact {
        const Slot *to;               // A place, or the receiver of a constructor.
        bool runs, drops;             // It runs other code. It runs a user `drop`.
        bool numbers;                 // It can store numbers.
        uint32_t result = UINT32_MAX; // Index in made, for an indirect or mutable store.
    };
    std::vector<std::vector<Fact>> facts;
    const Fact &fact(Position at) const { return facts[at.block][at.op - 1]; }
    // What can change each variable, and what can change any other storage.
    std::unordered_map<uint32_t, std::vector<Position>> changed;
    std::vector<Position> effects;
    std::vector<Position> steps; // All operations but plain calculations with numbers.
    std::vector<uint32_t> quiet; // The block to go on with: no effect lies in between.
    std::map<std::array<uint64_t, 4>, Number> entry; // What storage holds when a block starts.
    std::map<TypeId, bool> calls_drop;
    // The first walk can number all computations with immutable inputs.
    // Build the change index only if a value needs a memory lookup.
    enum Phase { Direct, NeedsLoads, Resolve } phase = Direct;
    std::vector<bool> in_loop;

    const Slot &slot(PlaceId id) const { return info[id.index].slot; }
    const front::Type &type(PlaceId id) const { return p.types[body.places[id].type]; }
    static bool number(const front::Type &t) {
        return t.pointer() || t.kind == front::Kind::Integer;
    }
    bool fixed(PlaceId id) const {
        return id && info[id.index].once && info[id.index].kind != Other;
    }
    static uint64_t key(Position at) { return uint64_t(at.block) << 32 | at.op; }

    // --- Which operations run other code, build a slot or end one.

    bool has_drop(TypeId id) {
        auto &t = p.types[id];
        auto [it, fresh] = calls_drop.try_emplace(id, false);
        if (fresh && t.advanced)
            it->second =
                t.drop || (t.base && has_drop(t.base)) ||
                (t.kind == front::Kind::Array && has_drop(t.element)) ||
                std::ranges::any_of(t.fields, [&](auto f) { return has_drop(p.symbols[f].type); });
        return it->second;
    }
    bool drops(const Instruction &op) {
        return (op.code == Code::Drop || op.code == Code::GuardedDrop) &&
               (op.slot >= 0 || has_drop(body.places[op.dest].type));
    }
    // The caller has bound every field, so this call runs no user code.
    bool binds_fields(const Instruction &op) const {
        return constructor(p, op) && p.symbols[op.symbol].attrs.fieldwise &&
               std::ranges::all_of(p.symbols[op.symbol].initializers,
                                   [](auto &entry) { return bool(entry.parameter); });
    }
    const Slot *stored(const Instruction &op) const {
        // Registering a union for cleanup selects no member.
        if (op.flag_only || (op.code == Code::Activate && type(op.dest).native_union()))
            return {};
        switch (op.code) {
        case Code::Call:
            if (constructor(p, op))
                return &info[op.args.front().index].value;
            [[fallthrough]];
        case Code::Activate:
        case Code::Relocate:
        case Code::Copy:
        case Code::CommitCopy:
        case Code::Convert:
        case Code::BitCast:
        case Code::Address:
        case Code::Value:
        case Code::Zero:
        case Code::String:
        case Code::Function:
        case Code::Unary:
        case Code::Binary:
        case Code::ReadTable:
            if (op.dest)
                return &slot(op.dest);
            [[fallthrough]];
        default:
            return {};
        }
    }
    const Slot *ends(const Instruction &op) const {
        if (op.code == Code::Relocate)
            return &slot(op.left);
        return op.code == Code::Drop || op.code == Code::BeginInit ? &slot(op.dest) : nullptr;
    }

    // --- How two slots relate.

    // The slot, then each inline array around an unknown subscript of it.
    template <class F> bool around(const Slot &s, F test) const {
        for (auto at = &s;; at = &slot(at->at.array)) {
            if (test(*at))
                return true;
            if (!at->at.array)
                return false;
        }
    }
    enum Inside { Anything, Owned };
    // Bytes and union payloads are not owned by the object around them.
    bool has(TypeId whole, uint64_t offset, TypeId part, Inside how) const {
        auto &t = p.types[whole];
        if (whole == part && !offset)
            return true;
        if (offset >= t.size)
            return false;
        if (t.kind == front::Kind::Array)
            return has(t.element, offset % p.types[t.element].size, part, how);
        if (how == Owned && t.native_union())
            return false;
        if (t.base && has(t.base, offset, part, how))
            return true;
        return std::ranges::any_of(t.fields, [&](auto f) {
            auto start = p.symbols[f].bit_offset / 8;
            return start <= offset && has(p.symbols[f].type, offset - start, part, how);
        });
    }
    bool has(const Slot &whole, const Slot &part, Inside how) const {
        return part.at.unknown == whole.at.unknown &&
               has(whole.type, part.at.known - whole.at.known, part.type, how);
    }
    bool contains(const Slot &whole, const Slot &part, Inside how) const {
        return around(part, [&](const Slot &s) { return has(whole, s, how); });
    }
    // Only one member of a union is live. Building or ending a member leaves
    // the others inactive, whatever bytes they cover.
    const Slot &owner(PlaceId member) const { return slot(info[member.index].from); }
    bool other_member(const Slot &a, const Slot &b) const {
        auto outer = [&](PlaceId id) { return owner(id).at.member; };
        for (auto m = a.at.member; m; m = outer(m))
            for (auto n = b.at.member; n; n = outer(n)) {
                auto &x = p.symbols[body.places[m].symbol], &y = p.symbols[body.places[n].symbol];
                if (slot(m).at == slot(n).at && x.owner == y.owner &&
                    x.bit_offset == y.bit_offset && body.places[m].symbol != body.places[n].symbol)
                    return true;
            }
        return false;
    }
    // A Basic copy of a union never duplicates an Advanced payload.
    bool drops_payload(const Instruction &op, const Slot &s) const {
        auto m = s.at.member;
        return (op.code == Code::Copy || op.code == Code::CommitCopy) && m && type(m).advanced &&
               slot(op.dest) == owner(m);
    }
    // Whether one slot lies next to the other. The steps through an array are
    // whole elements, so a field never overlaps another field, whatever the
    // index is. With `valid`, only the unknown values in it are the same now.
    bool apart(const Slot &a, const Slot &b, const Slot *valid = nullptr) const {
        bool same = !valid && a.at.unknown == b.at.unknown;
        auto step = same ? 0 : steps_between(a.at.unknown, b.at.unknown, valid);
        auto distance = b.at.known - a.at.known;
        distance &= step - 1; // A zero step denotes the full address space.
        if (distance >= p.types[a.type].size && step - distance >= p.types[b.type].size)
            return true;
        return !same && separate_fields(a, b, valid);
    }
    // In the target address ring, the stride is gcd(2^64, coefficients).
    // Only the least significant set bit of their union is needed.
    uint64_t steps_between(uint32_t a, uint32_t b, const Slot *valid) const {
        auto find = [&](uint32_t sum, uint32_t value) {
            return std::ranges::find(terms(sum), value, &Term::value);
        };
        auto cancels = [&](uint32_t sum, uint32_t value) {
            return find(sum, value) != terms(sum).end() &&
                   (!valid || sums[value].since == Position{} ||
                    find(valid->at.unknown, value) != terms(valid->at.unknown).end());
        };
        uint64_t factors = 0;
        for (auto [value, factor] : terms(a))
            factors |= cancels(b, value) ? factor - find(b, value)->factor : factor;
        for (auto [value, factor] : terms(b))
            if (!cancels(a, value))
                factors |= factor;
        return factors & (0 - factors);
    }
    // Whether a store at `then` leaves a slot alone that is used at `now`. An
    // address without a known variable was found when it was used. It can lead
    // to each variable that other code knew by that time.
    bool disjoint(const Slot &a, Position then, const Slot &b, Position now,
                  const Slot *valid = nullptr) {
        if (a.at.root != b.at.root)
            return a.at.root ? b.at.root || !shared(a, now) : !shared(b, then);
        return around(a, [&](const Slot &x) {
            return around(b, [&](const Slot &y) { return apart(x, y, valid); });
        });
    }
    // Whether other code knows the address of this variable from the start.
    // The caller builds a non-relocatable parameter or result in place.
    bool outside(PlaceId root) const {
        auto storage = root ? body.places[root].storage : Storage::Global;
        return storage == Storage::Global || storage == Storage::Receiver ||
               ((storage == Storage::Parameter || storage == Storage::Result) &&
                !type(root).relocatable);
    }
    // No other code ever knows it.
    bool secret(PlaceId root) const { return !outside(root) && !escapes.contains(root); }
    // Whether other code may know the address of this slot by now.
    bool shared(const Slot &s, Position now) {
        auto root = s.at.root;
        if (outside(root))
            return true;
        auto known = escapes.find(root);
        if (known == escapes.end())
            return false;
        auto &[work, first] = known->second;
        if (first.empty())
            first.resize(order.size(), UINT32_MAX);
        while (!work.empty()) {
            auto at = work.back();
            work.pop_back();
            if (first[at.block] <= at.op)
                continue;
            first[at.block] = at.op;
            auto &ops = body.blocks[order[at.block]].instructions;
            if (std::none_of(ops.begin() + (std::max(at.op, 1u) - 1), ops.end(),
                             [&](auto &op) { return scope(op, s); }))
                for (auto to : next[at.block])
                    work.push_back({to, 0});
        }
        return first[now.block] <= now.op;
    }

    // --- Walking back.

    enum Step { Further, Path, Stop, Before };
    using Parts = std::vector<Position>; // In order, the latest first.
    // Each path records the slot it needs, stores to parts of it, guards
    // that were switched on, and whether the slot can hold
    // a value.
    struct Seen {
        const Slot *slot = nullptr;
        Parts parts;
        // Where the number of a part got its value, and the part. Before this
        // point the part can be in any element of an array.
        std::set<std::pair<Position, Position>> starts;
        std::set<Position> anywhere; // The parts for which that is so by now.
        std::set<PlaceId> on;
        // At a wide acyclic join we can forget which elements were rebuilt.
        // This many bytes at most could have been completed on any one arm.
        std::optional<uint64_t> credit;
        bool there = false;
        bool covers(const Seen &other) const {
            return (there || (!other.there && slot == other.slot && credit >= other.credit &&
                              std::ranges::includes(parts, other.parts, std::greater{}) &&
                              std::ranges::includes(anywhere, other.anywhere))) &&
                   std::ranges::includes(on, other.on);
        }
    };
    // Visit the operations before `now` on every path, the latest first,
    // and the start of each block. A path ends where the visitor says so.
    // `Before` goes on in front of a loop and leaves out its other rounds.
    // Return false if the visitor gives up. A path that has seen less than
    // another one through the same block needs no visit of its own. `alone`
    // holds while all paths are one. The list names the operations to visit.
    template <class F> bool back(Position now, const std::vector<Position> &list, F visit) {
        auto use = now;
        bool crossed_back_edge = false;
        std::map<uint32_t, std::vector<Seen>> reached, work;
        std::vector<Seen> ways(1);
        for (;;) {
            poll(cancel);
            auto &ops = body.blocks[order[now.block]].instructions;
            auto first = std::ranges::lower_bound(list, now);
            for (auto &seen : ways) {
                auto step = Further;
                for (auto it = first; step == Further;) {
                    if (it == list.begin() || std::prev(it)->block != now.block) {
                        step = visit(nullptr, Position{now.block}, seen, work.empty());
                        break;
                    }
                    --it;
                    step = visit(&ops[it->op - 1], *it, seen, work.empty());
                }
                if (step == Stop)
                    return false;
                if (step == Path)
                    continue;
                auto less = [&](auto &other) { return seen.covers(other); };
                auto more = [&](auto &other) { return other.covers(seen); };
                auto skip = &list == &effects && quiet[now.block] != now.block;
                auto &ways_in = previous[now.block];
                for (auto from : skip ? std::span(&quiet[now.block], 1) : std::span(ways_in)) {
                    if (step == Before && from >= now.block)
                        continue;
                    // Only a block in a loop can recur on the same path.
                    // Keep a second copy there to recognize a completed walk.
                    crossed_back_edge |= from >= now.block;
                    auto &known = in_loop[from] ? reached[from] : work[from];
                    if (std::ranges::any_of(known, more))
                        continue;
                    std::erase_if(known, less);
                    if (!in_loop[from] && !crossed_back_edge && !known.empty() &&
                        (known.size() == 16 || seen.credit || known.front().credit) &&
                        combine(known, seen, use))
                        continue;
                    if (known.size() == 16)
                        return false;
                    if (in_loop[from]) {
                        std::erase_if(work[from], less);
                        known.push_back(seen);
                    }
                    if (skip || ways_in.size() == 1)
                        work[from].push_back(std::move(seen));
                    else
                        work[from].push_back(seen);
                }
            }
            if (work.empty())
                return true;
            // Without a loop, all later blocks are done by now.
            auto last = std::prev(work.end());
            now = {last->first, uint32_t(body.blocks[order[last->first]].instructions.size()) + 1};
            ways = std::move(last->second);
            work.erase(last);
        }
    }
    const Instruction &operation(Position at) const {
        return body.blocks[order[at.block]].instructions[at.op - 1];
    }
    static bool scope(const Instruction &op, const Slot &s) {
        return (op.code == Code::Live || op.code == Code::Dead) && op.dest == s.at.root;
    }

    // --- Numbers.

    Number fresh(Position now) {
        auto n = uint32_t(sums.size());
        sums.push_back({uint32_t(coefficients.size()), 1, now});
        coefficients.push_back({n, 1});
        return {n};
    }
    Number named(const Name &name, Position since) {
        auto [it, added] = names.try_emplace(name, uint32_t(sums.size()));
        return added ? fresh(since) : Number{it->second};
    }
    Position since(const Number &n) const { return sums[n.unknown].since; }
    Number constant(uint64_t bits, const front::Type &t) const {
        TargetNumber n{bits & t.mask(), {unsigned(8 * t.size), t.is_signed}};
        return {.known = *n.convert({64})};
    }
    Number sum(Number a, const Number &b, uint64_t times) {
        a.known += times * b.known;
        if (!b.unknown)
            return a;
        auto left = terms(a.unknown);
        llvm::SmallVector<Term, 8> total(left.begin(), left.end());
        for (auto [value, factor] : terms(b.unknown)) {
            auto at = std::ranges::lower_bound(total, value, {}, &Term::value);
            if (at == total.end() || at->value != value)
                at = total.insert(at, {value, 0});
            at->factor += times * factor;
            if (!at->factor) {
                total.erase(at);
                // A loop index can cancel out of the address but still
                // determine its enclosing array, member or typed stride.
                if (sums[value].since != Position{}) {
                    a.array = a.member = {};
                    a.layout = 0;
                }
            }
        }
        a.unknown = index(total, a.unknown, b.unknown, times);
        return a;
    }
    // A long sum counts as one unknown value, so that it stays cheap.
    uint32_t index(std::span<const Term> total, uint32_t left, uint32_t right, uint64_t scale) {
        if (total.empty() || (total.size() == 1 && total[0].factor == 1))
            return total.empty() ? 0 : total[0].value;
        Position last;
        for (auto term : total)
            last = std::max(last, sums[term.value].since);
        if (total.size() > 8)
            return named({Long, left, right, scale}, last).unknown;
        Name name{Several};
        name.reserve(1 + 2 * total.size());
        for (auto [value, factor] : total)
            name.insert(name.end(), {value, factor});
        auto [it, added] = names.try_emplace(std::move(name), uint32_t(sums.size()));
        if (added) {
            sums.push_back({uint32_t(coefficients.size()), uint32_t(total.size()), last});
            coefficients.insert(coefficients.end(), total.begin(), total.end());
        }
        return it->second;
    }
    Number value(PlaceId id, Position now) {
        auto &place = body.places[id];
        if (info[id.index].kind != Numbered || place.is_volatile || place.bit_width)
            return fresh(now);
        if (info[id.index].once)
            return info[id.index].value.at;
        if (phase == Resolve)
            return load(slot(id), now, 0);
        phase = NeedsLoads;
        return fresh(now);
    }
    // A field that came with its whole structure from another place.
    std::optional<Number> copied(const Instruction &op, const Slot &to, const Slot &x, Position at,
                                 int copies) {
        auto offset = x.at.known - to.at.known;
        if (op.code != Code::Copy || copies == 8 || x.at.unknown != to.at.unknown ||
            offset >= p.types[to.type].size)
            return {};
        auto from = Slot{slot(op.left).at, x.type};
        from.at.known += offset;
        if (offset)
            from.at.layout = 0;
        return load(from, at, copies + 1);
    }
    // Name an unknown after the last operation that could have changed it
    // or the last block common to all paths. If no operation in a loop can
    // change this storage, keep its value from before the loop.
    Number load(const Slot &x, Position now, int copies) {
        // An immutable local is written once per execution of its binding.
        // Reading it through its address must keep the same dependencies.
        if (auto id = x.at.root; fixed(id))
            return x == slot(id) ? value(id, now) : fresh(now);
        auto &list = secret(x.at.root) ? changed[x.at.root.index] : effects;
        auto start = [&](uint32_t block) {
            return std::array<uint64_t, 4>{x.at.unknown, x.at.known, x.type.index, block};
        };
        std::optional<Number> found;
        Position common;
        bool passed = false;
        auto changed_at = [&](Position at) {
            return named({Changed, x.at.unknown, x.at.known, x.type.index, key(at)}, at);
        };
        auto take = [&](const Number &n) {
            if (!found) {
                found = n;
                return Path;
            }
            if (*found != n)
                return Stop;
            // Equal addresses can carry different evidence. For example,
            // either union member can have the same address. Keep only
            // facts established on every incoming path.
            if (found->root != n.root)
                found->root = {};
            if (found->array != n.array)
                found->array = {};
            if (found->member != n.member)
                found->member = {};
            if (layouts[found->layout] != layouts[n.layout])
                found->layout = 0;
            return Path;
        };
        auto visit = [&](const Instruction *op, Position at, Seen &, bool alone) {
            if (!op && alone && !found)
                common = at;
            // Before this point the address stood for another place. The walk
            // leaves out other rounds of a loop, so positions only go down.
            if (at <= since(x.at))
                return take(changed_at(since(x.at)));
            if (!op) {
                passed |= at.block == now.block;
                if (auto it = entry.find(start(at.block)); it != entry.end())
                    return take(it->second);
                if (!at.block || repeats(at.block, x, now, list))
                    return take(changed_at(at));
                return loops[at.block].empty() ? Further : Before;
            }
            if (auto &to = fact(at).to) {
                if (*to == x && fact(at).result != UINT32_MAX)
                    return take(made[fact(at).result]);
                if (auto n = copied(*op, *to, x, at, copies))
                    return take(*n);
            }
            return changes(*op, at, x, now) ? take(changed_at(at)) : Further;
        };
        auto result = back(now, list, visit) && found ? *found : changed_at(common);
        if (passed)
            entry[start(now.block)] = result;
        return result;
    }
    // Whether an operation can change this storage.
    bool changes(const Instruction &op, Position at, const Slot &x, Position now) {
        auto &f = fact(at);
        return scope(op, x) || (f.numbers && !disjoint(*f.to, at, x, now)) ||
               (f.runs && shared(x, at));
    }
    // Whether the storage can have another value in each round of a loop. A
    // `goto` into a loop can come from anywhere.
    bool repeats(uint32_t head, const Slot &x, Position now, const std::vector<Position> &list) {
        auto &blocks = loops[head];
        return std::ranges::any_of(blocks, [&](uint32_t n) {
            auto at = std::ranges::lower_bound(list, Position{n});
            for (; at != list.end() && at->block == n; ++at)
                if (changes(operation(*at), *at, x, now))
                    return true;
            return !n;
        });
    }
    // Pointer arithmetic stays in an array. It can lead out of anything
    // else, such as the field or the union member that it starts from.
    void leave(Number &n, TypeId element) const {
        if (n.array && type(n.array).element != element)
            n.array = {};
        n.member = {};
    }
    Number subscript(PlaceId id, syntax::ExprId source, Position now) {
        if (source) {
            auto v = constants.value(source);
            if (v.known() && !v.data.symbolic())
                return constant(v.data.bits, p.types[v.data.type]);
        }
        return value(id, now);
    }
    Number result(const Instruction &op, Position now) {
        auto &t = type(op.dest);
        // Any other pure operation gives equal results for equal operands. The
        // types matter: `x >> 63` depends on the sign, `p - q` on the element.
        auto other = [&] {
            auto kind = [&](PlaceId id) { return body.places[id].type.index; };
            Name name{Operation, uint64_t(op.code), kind(op.dest), op.text.size()};
            name.insert(name.end(), op.text.begin(), op.text.end());
            Position last;
            for (auto id : {op.left, op.right})
                if (id) {
                    auto v = value(id, now);
                    name.insert(name.end(), {kind(id), v.unknown, v.known});
                    last = std::max(last, since(v));
                }
            return named(name, last);
        };
        switch (op.code) {
        case Code::Value:
            return constant(op.bits, t);
        case Code::Address:
            return slot(op.left).at;
        case Code::Copy:
            return value(op.left, now);
        case Code::Convert:
        case Code::BitCast: {
            auto &from = type(op.left);
            if (!number(from))
                return other();
            auto n = value(op.left, now);
            if (!n.unknown && !t.pointer())
                return constant(n.known, t);
            // A cast can lead out of the element or member that it starts from.
            if (!from.pointer() || !t.pointer() || !p.types.derived(from.element, t.element))
                n.array = n.member = {};
            // Arithmetic on integers can lead from one variable to another.
            if (!t.pointer()) {
                n.root = {};
                n.layout = 0;
            }
            bool exact = t.size == 8 || (from.size < t.size && (!from.is_signed || t.is_signed)) ||
                         (from.size == t.size && from.is_signed == t.is_signed);
            return exact ? n : other();
        }
        case Code::Unary:
        case Code::Binary: {
            if (!op.right || (op.text != "+" && op.text != "-"))
                return other();
            auto &l = type(op.left), &r = type(op.right);
            if (t.pointer()) {
                bool first = l.pointer();
                auto n = value(first ? op.left : op.right, now);
                auto by = subscript(first ? op.right : op.left, op.subscript, now);
                auto size = p.types[t.element].size;
                leave(n, t.element);
                project(n, size);
                return sum(n, by, op.text == "-" ? 0 - size : size);
            }
            if (!number(l) || !number(r) || l.pointer())
                return other();
            auto n = sum(value(op.left, now), value(op.right, now), op.text == "-" ? -1 : 1);
            if (n.unknown && t.size < 8)
                return other(); // The result can wrap in a narrow type.
            return n.unknown ? n : constant(n.known, t);
        }
        default:
            return fresh(now);
        }
    }
    void define(const Instruction &op, Position now) {
        auto place = [&](Number at, bool watch) {
            auto &s = info[op.dest.index].slot;
            s.at = at;
            if (!p.types[s.type].size) // Such elements share one address.
                s.at.unknown = fresh(now).unknown;
            if (at.root && watch)
                info[at.root.index].watched = true;
        };
        switch (op.code) {
        case Code::Field: {
            auto at = slot(op.left).at;
            if (!at.layout || op.bits)
                project(at, at.layout ? 0 : type(op.left).size, op.bits);
            at.known += op.bits;
            bool member = type(op.left).native_union();
            if (member) {
                at.member = op.dest;
                info[op.dest.index].from = op.left;
            }
            return place(at, member);
        }
        case Code::Index: {
            auto at = op.bits ? value(op.left, now) : slot(op.left).at;
            auto n = subscript(op.right, op.subscript, now);
            if (!op.bits) {
                at.array = op.left;
                at.layout = 0; // Start another level of an inline array.
            } else if (n.unknown || n.known)
                leave(at, body.places[op.dest].type);
            project(at, type(op.dest).size);
            return place(sum(at, n, type(op.dest).size), true);
        }
        case Code::Deref:
            info[op.dest.index].from = op.left;
            return place(value(op.left, now), true);
        case Code::Activate:
            if (op.flag_only)
                info[slot(op.dest).at.root.index].watched = true;
            return;
        case Code::Call: // `p->read()` uses the variable without a `Deref`.
            if (calls_method(p, op))
                if (auto root = value(op.args.front(), now).root)
                    info[root.index].watched = true;
            break;
        default:
            break;
        }
        if (op.dest && info[op.dest.index].kind == Numbered && op.code != Code::Activate &&
            fact(now).to) {
            if (info[op.dest.index].once)
                info[op.dest.index].value.at = result(op, now);
            else if (phase == Resolve) {
                auto n = result(op, now);
                facts[now.block][now.op - 1].result = made.size();
                made.push_back(n);
            }
        }
    }

    // Note where the address of a variable goes to other code, into storage
    // that can change, or into a value that no longer shows the variable.
    void publish(const Instruction &op, Position now) {
        // A destructor can use the address that it saves only later.
        bool dropped = fact(now).drops;
        auto give = [&](const Number &n) {
            if (n.root)
                escapes[n.root].pending.push_back({now.block, now.op + dropped});
        };
        auto given = [&](PlaceId id) {
            if (fixed(id))
                give(info[id.index].value.at);
        };
        if (op.code == Code::Call) {
            // The caller binds the fields of a trivial fieldwise init.
            size_t first = fact(now).runs ? 0 : 1;
            for (size_t i = first; i < op.args.size(); ++i)
                given(op.args[i]);
            if (op.dest && !type(op.dest).relocatable)
                give(slot(op.dest).at);
        } else if (dropped) {
            give(slot(op.dest).at);
        } else if (op.code == Code::Address) {
            given(op.left); // The address of a pointer also leads to its pointee.
            if (!info[op.dest.index].once)
                give(slot(op.left).at);
        } else if (op.dest && info[op.dest.index].kind != Other && fact(now).to &&
                   (!info[op.dest.index].once || !info[op.dest.index].value.at.root)) {
            given(op.left);
            given(op.right);
        }
    }

    // --- The check.

    // Whether an operation switches this guard on or off, alone or together
    // with an object around it.
    std::optional<bool> switches(const Instruction &op, PlaceId guard) const {
        switch (op.code) {
        case Code::Activate:
        case Code::Relocate:
        case Code::Live:
        case Code::Dead:
        case Code::Drop:
        case Code::GuardedDrop:
        case Code::EndParts:
        case Code::Deactivate:
            break;
        default:
            return {};
        }
        auto changed = op.code == Code::Relocate ? op.left : op.dest;
        while (guard && guard != changed)
            guard = body.places[guard].parent;
        if (!guard)
            return {};
        return op.code == Code::Activate;
    }
    std::string name(PlaceId id) const {
        auto text = [&](PlaceId id) { return std::string(sources.text(body.places[id].origin)); };
        if (auto pointer = info[id.index].from; pointer && type(pointer).pointer()) {
            auto from = text(pointer);
            return from.starts_with('&') ? from.substr(1) : "*" + from;
        }
        auto &place = body.places[id];
        return place.symbol && place.storage != Storage::Projection ? p.symbols[place.symbol].name
                                                                    : text(id);
    }
    // Whether these stores could have built the slot again. A HUC structure
    // is built as a whole, and an array of them element by element. One store
    // starts an array of scalars or a C object.
    //
    // For an array, count the bytes that the stores can build at most. An
    // element with an unknown index can be anywhere, but it is only one.
    uint64_t capacity(const Slot &s, const Seen &seen, Position now) {
        const uint64_t size = p.types[s.type].size;
        if (seen.credit && s != *seen.slot)
            return size; // A forgotten store may have restored this particular part.
        auto element = [&](TypeId id) {
            while (p.types[id].kind == front::Kind::Array)
                id = p.types[id].element;
            return id;
        };
        auto leaf = element(s.type);
        auto &one = p.types[leaf];
        bool structure = one.kind == front::Kind::Record && !one.foreign && !one.native_union();
        std::vector<std::pair<uint64_t, uint64_t>> known; // Where such an element begins and ends.
        std::set<std::tuple<uint32_t, uint64_t, TypeId>> unknown;
        uint64_t built = seen.credit.value_or(0), last = 0;
        // Start next to the end. An in-place build commonly restores its
        // own slot immediately, even when many other stores follow it.
        for (auto it = seen.parts.rbegin(); it != seen.parts.rend(); ++it) {
            auto &to = *fact(*it).to;
            bool any = seen.anywhere.contains(*it);
            if (disjoint(to, *it, s, now, any ? seen.slot : nullptr))
                continue;
            if (to == s || !contains(s, to, Anything))
                return size; // A possible repair in another element of the same array.
            if (structure && to.type != leaf &&
                has(leaf, (to.at.known - s.at.known) % one.size, to.type, Anything))
                continue; // A field alone builds no structure.
            if (!structure || element(to.type) != leaf)
                return size;
            auto bytes = p.types[to.type].size;
            if (!any && has(s, to, Anything)) {
                known.push_back({to.at.known - s.at.known, to.at.known - s.at.known + bytes});
                continue;
            }
            // Only the activation at the end of a build counts. The same
            // operation can come twice, with another index each time.
            if (!one.advanced || (std::next(it) != seen.parts.rend() && *std::next(it) == *it))
                return size;
            if (operation(*it).code != Code::Activate ||
                (!any && !unknown.emplace(to.at.unknown, to.at.known, to.type).second))
                continue;
            built += std::min(size - built, bytes);
        }
        std::ranges::sort(known);
        for (auto [begin, end] : known) {
            built += std::min(size - built, end - std::min(end, std::max(begin, last)));
            last = std::max(last, end);
        }
        return built;
    }

    // Only one of the paths out of this block runs. Taking the largest
    // bound covers every choice. Stores before the join may add to the
    // bound, even if they repeat a forgotten element.
    bool combine(std::vector<Seen> &ways, const Seen &incoming, Position now) {
        auto slot = incoming.slot;
        if (!slot)
            return false;
        Seen merged{slot};
        bool array = p.types[slot->type].kind == front::Kind::Array;
        auto add = [&](const Seen &way) {
            if (way.slot != slot || way.there || !way.on.empty())
                return false;
            if (array) {
                auto bound = capacity(*slot, way, now);
                merged.credit = std::max(merged.credit.value_or(0), bound);
                return bound < p.types[slot->type].size;
            }
            // For a record, keep every store that might repair a field.
            // Restrict this union to addresses independent of the path.
            if (!way.starts.empty() || !way.anywhere.empty())
                return false;
            merged.parts.insert(merged.parts.end(), way.parts.begin(), way.parts.end());
            return true;
        };
        if (!add(incoming) || !std::ranges::all_of(ways, add))
            return false;
        if (!array) {
            std::ranges::sort(merged.parts, std::greater{});
            merged.parts.erase(std::ranges::unique(merged.parts).begin(), merged.parts.end());
        }
        ways.clear();
        ways.push_back(std::move(merged));
        return true;
    }

    Range range(const Slot &s) const {
        auto begin = s.at.known;
        auto size = p.types[s.type].size;
        auto end = begin + (size ? size - 1 : 0);
        // This index can filter an impossible search, never prove a match.
        // Widen a wrapping interval instead of losing either side of zero.
        if (end < begin)
            return {s.at.unknown, 0, UINT64_MAX};
        return {s.at.unknown, begin, end};
    }
    // Overlapping ends form one interval. On a path from a matching
    // activation, the use can succeed until the next end in that interval.
    // The DFS tree supplies one such path to each descendant. A guarded use
    // requires the full walk across blocks, since this path may be disabled.
    std::vector<Position> ready;
    size_t interval(const Range &r) const {
        auto after = std::ranges::upper_bound(ended, Range{r.unknown, r.end, UINT64_MAX});
        if (after == ended.begin() || std::prev(after)->unknown != r.unknown ||
            std::prev(after)->end < r.begin)
            return ended.size();
        return size_t(std::prev(after) - ended.begin());
    }
    bool can_end(const Slot &s, const Slot &query, Position now, bool guarded) const {
        auto r = range(s);
        auto i = interval(r);
        if (i == ended.size())
            return false;
        if (s.at.member || s.at.array || &s != &query || r != ended[i])
            return true;
        auto at = ready[i];
        if (at.block == UINT32_MAX)
            return guarded; // The tree path from the entry has no end.
        if (!at.op || *fact(at).to != s)
            return true;
        if (at.block == now.block)
            return false;
        if (guarded)
            return true;
        // A sole successor is also reachable when another predecessor
        // discovered it first, as at the end of a conditional repair.
        auto &edges = next[at.block];
        auto start = edges.size() == 1 && edges.front() > at.block ? edges.front() : at.block;
        return now.block < start || now.block >= subtree_end[order[start].index];
    }
    void remember(const Instruction &op, Position now) {
        if (op.code == Code::Dead) {
            auto &end = info[op.dest.index].dead_until;
            end = std::max(end, subtree_end[order[now.block].index]);
            return;
        }
        if (auto from = ends(op))
            around(*from, [&](const Slot &s) {
                if (auto i = interval(range(s)); i != ended.size())
                    ready[i] = {};
                return false;
            });
        if (op.code == Code::Activate)
            if (auto &to = fact(now).to; to && !to->at.member && !to->at.array) {
                auto r = range(*to);
                auto i = interval(r);
                if (i != ended.size() && r == ended[i])
                    ready[i] = now;
            }
    }

    // A write may restore a value but cannot restore its storage. The DFS
    // path is a witness against an error unless it crosses Dead for this
    // root. Only then check the nearest boundary on every incoming path.
    bool expired(PlaceId id, const Slot &q, Span site, Position now, std::string_view action) {
        auto root = q.at.root;
        if (!root || now.block >= info[root.index].dead_until)
            return false;
        const Instruction *cause = nullptr;
        auto visit = [&](const Instruction *past, Position at, Seen &, bool) {
            if (!past)
                return at.block ? Further : Stop;
            if (!scope(*past, q))
                return Further;
            if (past->code == Code::Live)
                return Stop;
            cause = past;
            return Path;
        };
        if (!back(now, steps, visit) || !cause)
            return false;
        auto source = name(root);
        d.report(D::err_empty_slot, site,
                 {std::string(action), name(id), "the storage for '" + source + "' has ended"})
            .note(D::note_ended, cause->span, {source});
        return true;
    }

    void use(PlaceId id, Slot q, const Instruction &user, Position now, std::string_view action) {
        if (expired(id, q, user.span, now, action))
            return;
        if (q.at.root && !info[q.at.root.index].watched)
            return;
        if (!p.types[q.type].size ||
            !around(q, [&](const Slot &s) { return can_end(s, q, now, !user.guards.empty()); }))
            return;
        const Instruction *cause = nullptr;
        auto search = [&](const Instruction *op, Position at, Seen &seen) {
            // Before this point the number of the slot, or of a rebuilt part
            // of it, stood for another value: `i` had the value of another
            // round. Go on with the array around such a subscript.
            auto before = [&] {
                auto &starts = seen.starts;
                auto part = starts.lower_bound({at, {}});
                for (; part != starts.end() && part->first == at; part = starts.erase(part))
                    seen.anywhere.insert(part->second);
                while (at == since(seen.slot->at)) {
                    if (!seen.slot->at.array || seen.credit || !seen.parts.empty())
                        return false;
                    seen.slot = &slot(seen.slot->at.array);
                }
                return true;
            };
            if (!op)
                return before() ? Further : Stop;
            // A destructor changes the value first and ends the lifetime
            // after that.
            auto &past = *op;
            bool late = fact(at).drops;
            if (scope(past, q) || (!late && !before()))
                return Stop;
            auto &s = *seen.slot;
            bool element = &s != &q; // Any element of this array is meant.
            // Most operations concern something next to the slot.
            auto other = [&](const Slot &o) {
                return !(o.at.member && s.at.member) && apart(o, s);
            };
            const Slot *lost = nullptr;
            if (auto &to = fact(at).to; to && !other(*to)) {
                if (other_member(*to, s) || drops_payload(past, s))
                    lost = &s;
                else if (!element && *to != s &&
                         (contains(s, *to, Anything) ||
                          (s.at.array && to->at.array && slot(s.at.array) == slot(to->at.array)))) {
                    // Note a second run only if it can concern another place.
                    auto [place, end] = std::ranges::equal_range(seen.parts, at, std::greater{});
                    if (place == end || (end - place == 1 && seen.anywhere.contains(at))) {
                        seen.parts.insert(place, at);
                        if (since(to->at) != Position{})
                            seen.starts.insert({since(to->at), at});
                    }
                } else if (!disjoint(*to, at, s, now))
                    return Stop;
            }
            if (auto from = ends(past); from && !other(*from)) {
                if (!element && contains(s, *from, Owned))
                    lost = from;
                else if (contains(*from, s, Anything) || other_member(*from, s))
                    lost = &s;
            }
            if (lost) {
                if (capacity(*lost, seen, now) < p.types[lost->type].size) {
                    // In a loop, another line explains more than the use itself.
                    cause = cause && cause != &user ? cause : &past;
                    return Path;
                }
                if (lost == &s)
                    return Stop;
            }
            // The same read was checked already. It was fine on some path.
            bool read = past.code == Code::Copy && at < now && slot(past.left) == s;
            return read || (late && !before()) || (fact(at).runs && shared(q, at)) ? Stop : Further;
        };
        auto visit = [&](const Instruction *past, Position at, Seen &seen, bool) {
            if (!past && !at.block)
                return Stop;
            // The use happens only where every guard is on. The last change
            // of a guard decides, so look for it even if there is a value.
            for (auto guard : user.guards)
                if (auto on = past ? switches(*past, guard) : std::nullopt;
                    on && !seen.on.contains(guard)) {
                    if (!*on)
                        return Path;
                    seen.on.insert(guard);
                }
            if (!seen.slot)
                seen.slot = &q;
            if (!seen.there) {
                auto step = search(past, at, seen);
                if (step != Stop)
                    return step;
                seen.there = true;
            }
            auto known = [&](PlaceId guard) { return seen.on.contains(guard); };
            return std::ranges::all_of(user.guards, known) ? Stop : Further;
        };
        bool all = back(now, steps, visit);
        if (!all || !cause)
            return;
        bool moved = cause->code == Code::Relocate;
        auto from = moved ? cause->left : cause->dest;
        d.report(D::err_empty_slot, user.span,
                 {std::string(action), name(id), "a required value is missing"})
            .note(moved ? D::note_moved : D::note_ended, cause->span, {name(from)});
    }
    void check(const Instruction &op, Position now) {
        if (op.code == Code::BeginInit) {
            expired(op.dest, slot(op.dest), op.span, now, "initialize");
            return;
        }
        if (auto to = fact(now).to; to && op.code != Code::Activate) {
            auto target = constructor(p, op) ? op.args.front() : op.dest;
            if (expired(target, *to, body.places[target].origin, now, "write to"))
                return;
        }
        auto uses = [&](PlaceId id, std::string_view action) {
            use(id, slot(id), op, now, action);
        };
        switch (op.code) {
        case Code::Observe:
            return uses(op.dest, op.text);
        case Code::Drop:
        case Code::GuardedDrop:
            return uses(op.dest, "destroy");
        case Code::Relocate:
            return uses(op.left, "move");
        case Code::Copy:
        case Code::BitCast:
        case Code::ReadTable:
            return uses(op.left, "read");
        case Code::Call:
            if (calls_method(p, op)) {
                auto self = op.args.front();
                use(self, {value(self, now), type(self).element}, op, now, "use");
            }
            return;
        default:
            return;
        }
    }

    // Reverse postorder puts a definition before its uses.
    void visit_blocks() {
        std::vector<std::vector<uint32_t>> after(body.blocks.size());
        subtree_end.assign(body.blocks.size(), UINT32_MAX);
        std::vector<std::pair<BlockId, bool>> work{{BlockId{0}, false}};
        while (!work.empty()) {
            auto [id, done] = work.back();
            work.pop_back();
            if (done) {
                order.push_back(id);
                continue;
            }
            if (subtree_end[id.index] != UINT32_MAX)
                continue;
            poll(cancel);
            subtree_end[id.index] = order.size();
            work.emplace_back(id, true);
            auto visit = [&](BlockId to) {
                if (to) {
                    after[id.index].push_back(to.index);
                    work.emplace_back(to, false);
                }
            };
            auto &end = body.blocks[id].end;
            if (end.selector) {
                auto v = end.kind == End::Switch ? constants.value(end.selector)
                                                 : constants.outcome(end.selector);
                if (v.known() && !v.data.symbolic()) {
                    visit(end.selected(v.data.bits));
                    continue;
                }
            }
            end.each_successor(visit);
        }
        std::ranges::reverse(order);
        std::vector<uint32_t> rank(body.blocks.size());
        for (uint32_t n = 0; n < order.size(); ++n) {
            auto id = order[n].index;
            rank[id] = n;
            subtree_end[id] = order.size() - subtree_end[id];
        }
        previous.resize(order.size());
        next.reserve(order.size());
        loops.resize(order.size());
        in_loop.resize(order.size());
        for (uint32_t n = 0; n < order.size(); ++n) {
            next.push_back(std::move(after[order[n].index]));
            for (auto &to : next.back()) {
                to = rank[to];
                previous[to].push_back(n);
            }
        }
        // The blocks on the way from the head of a loop back to the head.
        std::vector<uint32_t> added(order.size(), UINT32_MAX);
        for (uint32_t head = 0; head < order.size(); ++head) {
            auto &blocks = loops[head];
            auto add = [&](uint32_t n) {
                if (std::exchange(added[n], head) != head)
                    blocks.push_back(n);
            };
            for (auto from : previous[head])
                if (from >= head) {
                    add(head);
                    add(from);
                }
            for (size_t i = 1; i < blocks.size(); ++i)
                std::ranges::for_each(previous[blocks[i]], add);
            for (auto block : blocks)
                in_loop[block] = true;
        }
    }
    template <class F> bool each(F visit) {
        for (uint32_t n = 0; n < order.size(); ++n) {
            poll(cancel);
            Position now{n, 0};
            for (auto &op : body.blocks[order[n]].instructions) {
                ++now.op;
                visit(op, now);
                if (d.stopped())
                    return false;
            }
        }
        return true;
    }

    // --- Prepare the tables used by the searches.

    bool prepare() {
        auto count = body.places.size();
        info.reserve(count);
        facts.reserve(order.size());
        sums.reserve(count + 1);
        coefficients.reserve(count);
        for (uint32_t n = 0; n < count; ++n) {
            PlaceId id{n};
            auto &s = body.places[id];
            Number at;
            if (s.parent) {
                at = slot(s.parent).at;
                at.known += s.symbol ? p.symbols[s.symbol].bit_offset / 8 : 0;
            } else if (s.storage != Storage::Projection) {
                // Deref, Index and Field supply their own address.
                at = fresh({});
                at.root = id;
            }
            auto &t = p.types[s.type];
            auto &place = info.emplace_back();
            place.slot = {at, s.type};
            place.value.type = t.element;
            place.once = s.storage != Storage::Projection && s.storage != Storage::Global &&
                         (!s.symbol || !p.symbols[s.symbol].mut);
            place.watched = s.storage == Storage::Global || !s.symbol;
            if (number(t))
                place.kind =
                    s.storage == Storage::Temporary && !t.pointer() ? TemporaryInteger : Numbered;
        }
        for (auto id : order)
            facts.emplace_back(body.blocks[id].instructions.size());
        // All slots have stable addresses now. A constructor's destination
        // is the pointee slot of its receiver, including after renumbering.
        if (!each([&](auto &op, auto now) {
                auto &f = facts[now.block][now.op - 1];
                f.to = stored(op);
                // Integer temporaries that feed only a condition or a discarded
                // expression cannot contribute to an address.
                if (op.code == Code::Index || op.code == Code::Address ||
                    (op.dest && info[op.dest.index].kind != Other)) {
                    for (auto id : {op.left, op.right})
                        if (id && info[id.index].kind == TemporaryInteger)
                            info[id.index].kind = Numbered;
                }
                f.drops = drops(op);
                bool fields = binds_fields(op);
                f.runs = f.drops || (op.code == Code::Call && !fields);
                if (op.dest && op.code != Code::Activate && f.to) {
                    auto &place = info[op.dest.index];
                    if (std::exchange(place.written, true))
                        place.once = false;
                }
            }))
            return false;
        // Only an input needs an initial number. The unique definition of
        // each other fixed value precedes all its uses.
        for (auto &place : info)
            if (place.kind == Numbered && place.once && !place.written)
                place.value.at = fresh({});
        return true;
    }

    bool index_changes() {
        std::vector<bool> busy(order.size());
        busy[0] = true;
        if (!each([&](auto &op, auto now) {
                auto &f = facts[now.block][now.op - 1];
                // The caller has already stored the fields of a fieldwise init.
                f.numbers = f.to && !fixed(op.dest) && op.code != Code::Activate &&
                            (op.code != Code::Call || f.runs);
                bool scope = op.code == Code::Live || op.code == Code::Dead;
                auto root = f.numbers ? f.to->at.root : scope ? op.dest : PlaceId{};
                bool external = f.runs || (f.numbers && !root);
                if (root && !fixed(root)) {
                    if (secret(root))
                        changed[root.index].push_back(now);
                    else
                        external = true;
                }
                if (external) {
                    busy[now.block] = true;
                    effects.push_back(now);
                }
            }))
            return false;
        for (uint32_t n = 0; n < order.size(); ++n) {
            std::optional<uint32_t> before;
            if (std::ranges::none_of(loops[n], [&](uint32_t b) { return busy[b]; }))
                for (auto from : previous[n])
                    if (from < n) {
                        auto last = busy[from] ? from : quiet[from];
                        before = before && *before != last ? n : last;
                    }
            quiet.push_back(before.value_or(n));
        }
        phase = Resolve;
        return true;
    }

    bool index_ends() {
        if (!each([&](auto &op, auto now) {
                const auto &f = fact(now);
                if (phase == Resolve)
                    define(op, now);
                if (op.code == Code::Live || op.code == Code::Dead || !fixed(op.dest) || f.runs ||
                    ends(op) ||
                    (info[op.dest.index].kind == Numbered &&
                     since(info[op.dest.index].value.at) == now) ||
                    (op.code == Code::Copy && !info[op.left.index].once))
                    steps.push_back(now);
                auto lost = [&](const Slot &s) {
                    ended.push_back(range(s));
                    return false;
                };
                if (auto from = ends(op))
                    around(*from, lost);
                // Storing one member of a union ends the others.
                if (auto &to = f.to) {
                    if (p.types[to->type].native_union())
                        around(*to, lost);
                    for (auto m = to->at.member; m; m = owner(m).at.member)
                        around(owner(m), lost);
                }
            }))
            return false;
        std::ranges::sort(ended);
        size_t size = 0;
        for (auto &r : ended)
            if (size && ended[size - 1].unknown == r.unknown && r.begin <= ended[size - 1].end)
                ended[size - 1].end = std::max(ended[size - 1].end, r.end);
            else
                ended[size++] = r;
        ended.resize(size);
        ready.assign(size, {UINT32_MAX, 0});
        return true;
    }

  public:
    Lifetimes(const Body &b, const Program &program, const Sources &s, Diagnostics &diags,
              std::stop_token cancel)
        : body(b), p(program), sources(s), d(diags), cancel(cancel),
          constants(program, diags, s, cancel) {}

    bool run() {
        visit_blocks();
        if (!prepare())
            return false;
        // A pointer in mutable storage is published as soon as it is
        // stored there. Finding escapes needs no memory lookups.
        if (!each([&](auto &op, auto now) {
                define(op, now);
                publish(op, now);
            }))
            return false;
        if (phase == NeedsLoads && !index_changes())
            return false;
        if (!index_ends())
            return false;
        return each([&](auto &op, auto now) {
            check(op, now);
            remember(op, now);
        });
    }
};

// Place IDs follow declaration order. An address can survive the end
// of a named local only through older storage. A temporary can end
// before even a fresh fixed pointer. Follow direct projections only.
bool can_outlive(const Body &body, const Program &p, std::stop_token cancel) {
    uint32_t first_store = PlaceId::invalid, last_local = 0;
    std::vector<PlaceId> bases(body.places.size());
    auto root = [&](PlaceId id) {
        while (body.places[id].parent)
            id = body.places[id].parent;
        return bases[id.index] ? bases[id.index] : id;
    };
    for (auto &block : body.blocks) {
        poll(cancel);
        for (auto &op : block.instructions) {
            if (op.code == Code::Field || (op.code == Code::Index && !op.bits)) {
                bases[op.dest.index] = root(op.left);
                continue;
            }
            if (op.code != Code::Address && op.code != Code::Copy && op.code != Code::Convert &&
                op.code != Code::Binary && op.code != Code::BitCast)
                continue;
            auto &type = p.types[body.places[op.dest].type];
            if (!type.pointer() && !type.aggregate())
                continue;
            auto id = root(op.dest);
            auto &target = body.places[id];
            if (target.storage == Storage::Argument)
                continue;
            if (op.code == Code::Address) {
                auto source = root(op.left);
                auto storage = body.places[source].storage;
                if (storage == Storage::Temporary)
                    return true;
                if (storage == Storage::Local || storage == Storage::Result)
                    last_local = std::max(last_local, source.index);
            }
            if (target.storage == Storage::Global || target.storage == Storage::Receiver ||
                target.storage == Storage::Projection)
                return true;
            if (target.symbol &&
                (p.symbols[target.symbol].mut || p.symbols[target.symbol].attrs.noinit))
                first_store = std::min(first_store, id.index);
        }
    }
    return first_store < last_local;
}

// Cleanup state already covers direct uses of tracked values. To see
// an ended local indirectly there must also be a surviving address.
bool needed(const Body &body, const Program &p, std::stop_token cancel) {
    auto type = [&](PlaceId id) -> auto & { return p.types[body.places[id].type]; };
    // A part that is never moved alone has no state. It follows its owner.
    auto followed = [&](const Instruction &op) {
        auto id = op.code == Code::Relocate ? op.left : op.dest;
        while (op.code != Code::Relocate && !body.places[id].tracked && body.places[id].parent)
            id = body.places[id].parent;
        return body.places[id].tracked;
    };
    bool ended = false, used = false;
    bool addressed = false;
    for (auto &block : body.blocks) {
        poll(cancel);
        for (auto &op : block.instructions) {
            switch (op.code) {
            case Code::Address:
                addressed = true;
                break;
            case Code::BeginInit:
                return true;
            case Code::Drop:
            case Code::GuardedDrop:
            case Code::Relocate:
                if (!followed(op))
                    return true;
                ended = true;
                break;
            case Code::Field: // Another member can end this one.
                if (type(op.left).native_union())
                    return true;
                break;
            case Code::Activate:
            case Code::Deactivate:
                used |= op.flag_only;
                break;
            case Code::Copy:
                used |= body.places[op.left].storage == Storage::Projection ||
                        type(op.left).aggregate();
                break;
            case Code::BitCast:
            case Code::Observe:
            case Code::ReadTable:
                used = true;
                break;
            case Code::Call:
                used |= calls_method(p, op);
                break;
            default:
                break;
            }
            if (ended && used)
                return true;
        }
    }
    return addressed && can_outlive(body, p, cancel);
}
} // namespace

bool check_lifetimes(const Body &body, const Program &p, const Sources &sources, Diagnostics &d,
                     std::stop_token cancel) {
    // The generated destructor has no source-level lifetime operations.
    if (body.role == Role::Destructor || !needed(body, p, cancel))
        return true;
    return Lifetimes(body, p, sources, d, cancel).run();
}
} // namespace huc::mir

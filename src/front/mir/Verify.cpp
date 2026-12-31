#include "huc/front/Mir.h"
#include <algorithm>
#include <bit>
#include <deque>
#include <set>
#include <sstream>

namespace huc::mir {
namespace {
void require(bool condition, Span span, std::string_view message) {
    if (!condition)
        throw CompilerError("MIR verifier", std::string(message), span);
}

// This solver reads only final instructions. It does not use the states
// computed by ownership analysis. A conditionally constructed temporary
// may be outside its lifetime on the other edge at a cleanup boundary.
void verify_cleanup(const Body &body, const Program &p) {
    enum : unsigned char { Outside = 1, Empty = 2, Active = 4 };
    std::vector<std::vector<unsigned char>> seen(body.blocks.size());
    std::vector<bool> reached(body.blocks.size());
    std::deque<BlockId> queue{{0}};
    seen[0].assign(body.places.size(), Outside);
    // Reconstruct part lifetimes from final instructions, including the
    // untouched siblings that have no state slot in the cleanup pass.
    auto set = [&](auto &&self, auto &state, PlaceId place, unsigned char status) -> void {
        state[place.index] = status;
        if (auto parts = body.parts.find(place); parts != body.parts.end())
            for (auto [_, child] : parts->second)
                self(self, state, child, status == Active ? Active : 0);
    };
    // The storage of a borrowed receiver belongs to the caller.
    for (auto id : body.params)
        if (body.places[id].storage == Storage::Receiver)
            set(set, seen[0], id, Empty);
    reached[0] = true;
    while (!queue.empty()) {
        auto id = queue.front();
        queue.pop_front();
        auto state = seen[id.index];
        auto &bb = body.blocks[id];
        for (auto &ins : bb.instructions) {
            auto available = [&](PlaceId slot) {
                if (slot && body.places[slot].tracked)
                    require(!(state[slot.index] & Outside), ins.span,
                            "access outside the storage lifetime");
            };
            available(ins.left);
            available(ins.right);
            for (auto arg : ins.args)
                available(arg);
            if (ins.code != Code::Live && ins.code != Code::Dead && ins.code != Code::GuardedDrop &&
                ins.code != Code::Deactivate)
                available(ins.dest);
            auto key = ins.code == Code::Relocate ? ins.left : ins.dest;
            if (!key)
                continue;
            auto &slot = body.places[key];
            if (!slot.tracked && !slot.parent)
                continue;
            auto v = state[key.index];
            auto whole = [&](auto &&self, PlaceId parent) -> void {
                if (auto it = body.parts.find(parent); it != body.parts.end())
                    for (auto [_, child] : it->second) {
                        require(state[child.index] == Active, ins.span, "use of a partial value");
                        self(self, child);
                    }
            };
            switch (ins.code) {
            case Code::Use:
            case Code::Observe:
            case Code::Select:
                require(v == Active, ins.span, "use without a live root");
                if (ins.code != Code::Select)
                    whole(whole, key);
                break;
            case Code::Activate:
                set(set, state, key, Active);
                break;
            case Code::Drop:
            case Code::Relocate:
            case Code::GuardedDrop: {
                if (ins.code == Code::GuardedDrop)
                    require(!ins.guards.empty(), ins.span, "missing cleanup flag");
                size_t guards = ins.guards.size();
                for (auto path = key; path; path = body.places[path].parent) {
                    if (guards && ins.guards[guards - 1] == path) {
                        require(body.places[path].flag, ins.span, "missing cleanup flag");
                        --guards;
                    } else if (state[path.index])
                        require(state[path.index] == Active, ins.span,
                                "destruction or relocation without a live root");
                }
                require(!guards, ins.span, "unrelated cleanup flag");
                if (v & Active)
                    whole(whole, key);
                set(set, state, key, Empty);
                break;
            }
            case Code::EndParts: {
                auto &t = p.types[slot.type];
                require(!t.drop, ins.span, "partial cleanup skipped user drop");
                auto parts = body.parts.find(key);
                auto ended = [&](SymbolId field) {
                    require(parts != body.parts.end() && parts->second.contains(field) &&
                                !(state[parts->second.at(field).index] & Active),
                            ins.span, "missing field cleanup");
                };
                for (auto field : t.fields)
                    if (p.types[p.symbols[field].type].advanced)
                        ended(field);
                if (t.base && p.types[t.base].advanced)
                    ended({});
                set(set, state, key, Empty);
                break;
            }
            case Code::Live:
                require(v == Outside, ins.span, "storage already live");
                set(set, state, key, Empty);
                break;
            case Code::Dead:
                require(!(v & Active) || !p.types[slot.type].advanced, ins.span,
                        "cleanup omitted at a lifetime boundary");
                set(set, state, key, Outside);
                break;
            case Code::Deactivate:
                set(set, state, key, Empty);
                break;
            default:
                break;
            }
        }
        if (bb.end.kind == End::Return) {
            for (uint32_t j = 0; j < state.size(); ++j) {
                auto &slot = body.places[PlaceId{j}];
                if (slot.tracked && p.types[slot.type].advanced) {
                    auto root = PlaceId{j};
                    while (body.places[root].parent)
                        root = body.places[root].parent;
                    if (body.places[root].storage == Storage::Receiver)
                        require(state[j] == Active, bb.end.span, "partial receiver at return");
                    else
                        require(!(state[j] & Active), bb.end.span, "missing cleanup at return");
                }
            }
        }
        bb.end.each_successor([&](BlockId to) {
            auto &next = seen[to.index];
            // A body with no places still has a well-defined fixed point.
            bool changed = !reached[to.index];
            if (changed) {
                next = state;
                reached[to.index] = true;
            } else
                for (size_t j = 0; j < state.size(); ++j) {
                    auto bits = next[j] | state[j];
                    if (bits != next[j]) {
                        changed = true;
                        next[j] = bits;
                    }
                }
            if (changed)
                queue.push_back(to);
        });
    }
}

void verify_call(const Instruction &op, const Body &body, const Program &p) {
    auto type = [&](PlaceId id) { return body.places[id].type; };
    require(op.signature.index < p.types.size() && p.types[op.signature].callable(), op.span,
            "invalid call type");
    auto &sig = p.types[op.signature].signature;
    if (op.symbol) {
        require(op.symbol.index < p.symbols.size() && p.symbols[op.symbol].type == op.signature,
                op.span, "wrong callee type");
        if (op.slot >= 0)
            require(op.slot == p.symbols[op.symbol].slot, op.span, "virtual slot mismatch");
    } else
        require(op.left && type(op.left) == op.signature, op.span, "invalid indirect call");
    auto expected = op.symbol && p.symbols[op.symbol].attrs.fieldwise ? 1 : sig.parameters.size();
    require(op.args.size() == expected || (sig.variadic && op.args.size() >= expected), op.span,
            "argument count");
    for (size_t i = 0; i < op.args.size(); ++i) {
        auto slot = op.args[i];
        require(slot.index < body.places.size(), op.span, "invalid argument");
        if (i >= expected)
            continue;
        auto actual = type(slot), want = sig.parameters[i];
        // A call through an inherited method uses a pointer to the named
        // derived structure. Its base subobject is at the same address.
        require(actual == want ||
                    (i == 0 && p.types[actual].pointer() && p.types.rank(actual, want) >= 0),
                op.span, "argument type mismatch");
    }
    bool has_result = sig.result != front::void_type && sig.result != front::never_type;
    require(has_result == bool(op.dest) && (!op.dest || type(op.dest) == sig.result), op.span,
            "call result type");
}

void verify_op(const Instruction &op, const Body &body, const Program &p) {
    auto type = [&](PlaceId slot) {
        require(slot.index < body.places.size(), op.span, "missing operand");
        return body.places[slot].type;
    };
    if (op.code == Code::Call) {
        verify_call(op, body, p);
        return;
    }
    auto dest = type(op.dest);
    auto &t = p.types[dest];
    switch (op.code) {
    case Code::CommitCopy:
        require(t.aggregate(), op.span, "snapshot of a non-aggregate");
        [[fallthrough]];
    case Code::Copy:
    case Code::Relocate:
        require(type(op.left) == dest, op.span, "transfer type mismatch");
        if (op.code == Code::Relocate)
            require(t.advanced && t.relocatable, op.span, "invalid relocation");
        else
            require(!t.advanced, op.span, "implicit copy of an Advanced value");
        break;
    case Code::Function:
        require(t.callable() && op.symbol.index < p.symbols.size() &&
                    p.symbols[op.symbol].kind == front::SymbolKind::Function,
                op.span, "invalid function constant");
        if (t.slot())
            require(op.bits > 0 && op.bits < (uint64_t{1} << 31), op.span, "invalid slot encoding");
        break;
    case Code::Address: {
        auto object = type(op.left);
        require(t.pointer() && p.types.derived(object, t.element) &&
                    !body.places[op.left].bit_width,
                op.span, "invalid address operand");
        break;
    }
    case Code::Deref: {
        auto &ptr = p.types[type(op.left)];
        require(ptr.pointer() && ptr.element == dest, op.span, "invalid dereference");
        break;
    }
    case Code::Index: {
        auto &base = p.types[type(op.left)];
        require((op.bits ? base.pointer() : base.kind == front::Kind::Array) &&
                    base.element == dest && p.types[type(op.right)].kind == front::Kind::Integer,
                op.span, "invalid indexing");
        break;
    }
    case Code::Field: {
        auto &base = p.types[type(op.left)];
        auto &s = body.places[op.dest];
        auto bytes = s.bit_width ? (s.first_bit + s.bit_width + 7) / 8 : t.size;
        require(base.aggregate() && op.bits <= base.size && bytes <= base.size - op.bits, op.span,
                "projection outside parent");
        break;
    }
    case Code::BitCast:
        require(p.types.bit_castable(dest) && p.types.bit_castable(type(op.left)) &&
                    t.size == p.types[type(op.left)].size,
                op.span, "invalid bit reinterpretation");
        break;
    case Code::Binary:
        require(!p.types[type(op.right)].aggregate(), op.span, "invalid binary operand");
        [[fallthrough]];
    case Code::Unary:
    case Code::Convert:
        require(!t.aggregate() && !p.types[type(op.left)].aggregate(), op.span,
                "invalid scalar operation");
        break;
    case Code::Value:
    case Code::String:
        require(!t.aggregate(), op.span, "invalid scalar constant");
        break;
    case Code::SetTable:
    case Code::RestoreTable:
        require(t.dynamic, op.span, "table on nonvirtual type");
        break;
    case Code::ReadTable:
        require(dest == front::usize_type && p.types[type(op.left)].dynamic, op.span,
                "invalid table save");
        break;
    case Code::Live:
    case Code::Dead:
    case Code::Use:
    case Code::Select:
    case Code::EndParts:
    case Code::SetActive:
    case Code::DropIfActive:
    case Code::GuardedDrop:
        require(body.places[op.dest].tracked || body.places[op.dest].parent, op.span,
                "expected a tracked root or direct field");
        break;
    default:
        break;
    }
}

constexpr const char *names[] = {
    "live",       "use",        "conflict",   "begin_store",    "check_owner",   "activate",
    "deactivate", "set_active", "dead",       "drop_if_active", "drop",          "guarded_drop",
    "relocate",   "copy",       "const",      "string",         "function",      "zero",
    "unary",      "binary",     "convert",    "address",        "deref",         "field",
    "index",      "call",       "set_table",  "read_table",     "restore_table", "bit_as",
    "select",     "end_parts",  "begin_init", "observe",        "commit_copy"};
constexpr const char *ends[] = {"open",        "goto",        "branch", "return",
                                "unreachable", "fallthrough", "switch"};
} // namespace
void verify(const Body &body, const Program &p) {
    require(body.blocks.size() > 0, body.span, "empty function");
    for (auto &slot : body.places) {
        require(slot.type.index < p.types.size() && slot.type != front::error_type, slot.origin,
                "invalid runtime type");
        require(std::has_single_bit(slot.align), slot.origin, "invalid storage alignment");
        if (slot.flag)
            require(body.stage == Stage::Final && slot.tracked && p.types[slot.type].advanced,
                    slot.origin, "invalid active flag");
    }
    for (auto &[owner, parts] : body.parts) {
        require(owner.index < body.places.size(), body.span, "invalid field owner");
        auto type = body.places[owner].type;
        for (auto [field, child] : parts) {
            require(child.index < body.places.size() && owner.index < child.index, body.span,
                    "invalid field path");
            auto &place = body.places[child];
            require(place.parent == owner && place.symbol == field &&
                        place.storage == Storage::Projection,
                    place.origin, "wrong field owner");
            if (field)
                require(field.index < p.symbols.size() && p.symbols[field].owner == type &&
                            p.symbols[field].type == place.type,
                        place.origin, "wrong field type");
            else
                require(place.type == p.types[type].base, place.origin, "wrong base type");
        }
    }
    if (body.stage == Stage::Checked)
        require(body.blocks[BlockId{0}].reachable, body.span, "unreachable entry block");
    for (auto &block : body.blocks) {
        auto &end = block.end;
        require(end.kind != End::Open, end.span, "unterminated block");
        if (end.selector)
            require((end.kind == End::Branch || end.kind == End::Switch) &&
                        end.selector.index < p.exprs.size() && p.expr(end.selector).checked,
                    end.span, "invalid source selector");
        if (end.kind == End::Jump || end.kind == End::Branch)
            require(end.yes.index < body.blocks.size(), end.span, "invalid successor");
        if (end.kind == End::Branch)
            require(end.no.index < body.blocks.size() && end.condition.index < body.places.size(),
                    end.span, "invalid conditional");
        if (end.kind == End::Switch) {
            require(end.condition.index < body.places.size() && !end.arms.empty() && !end.no &&
                        (!end.yes || end.yes.index < body.blocks.size()),
                    end.span, "invalid switch");
            auto &t = p.types[body.places[end.condition].type];
            require(t.kind == front::Kind::Enum || t.kind == front::Kind::Integer ||
                        t.kind == front::Kind::Bool,
                    end.span, "invalid switch type");
            std::set<uint64_t> values;
            for (auto &arm : end.arms) {
                require(arm.target.index < body.blocks.size() && !arm.values.empty(), end.span,
                        "invalid switch arm");
                for (auto n : arm.values) {
                    bool valid = t.kind == front::Kind::Enum   ? t.enumerators.contains(n)
                                 : t.kind == front::Kind::Bool ? n <= 1
                                                               : n <= t.mask();
                    require(valid && values.insert(n).second, end.span, "invalid switch case");
                }
            }
            if (!end.yes) {
                bool exhaustive =
                    t.kind == front::Kind::Enum   ? values.size() == t.enumerators.size()
                    : t.kind == front::Kind::Bool ? values.size() == 2
                                                  : t.size < 8 && values.size() == t.mask() + 1;
                require(exhaustive, end.span, "incomplete switch");
            }
        } else
            require(end.arms.empty(), end.span, "unexpected switch arms");
        // Elaboration discards unreachable blocks and indexes every other
        // block's incoming state by place. Check both assumptions first.
        if (body.stage == Stage::Checked && block.reachable) {
            require(block.incoming.size() == body.places.size(), end.span,
                    "incomplete cleanup state");
            end.each_successor([&](BlockId next) {
                require(next.index < body.blocks.size() && body.blocks[next].reachable, end.span,
                        "unreachable successor of a reachable block");
            });
        }
        for (auto &op : block.instructions) {
            for (auto place : {op.dest, op.left, op.right})
                if (place)
                    require(place.index < body.places.size(), op.span, "invalid place");
            if (op.code != Code::GuardedDrop)
                require(op.guards.empty(), op.span, "unexpected cleanup guards");
            if (op.code == Code::CommitCopy) {
                auto i = &op - block.instructions.data();
                require(i >= 2 && block.instructions[i - 2].code == Code::Observe &&
                            block.instructions[i - 2].dest == op.left &&
                            block.instructions[i - 1].code == Code::BeginInit &&
                            block.instructions[i - 1].dest == op.dest,
                        op.span, "unpaired Basic copy");
            }
            if (body.stage == Stage::Final)
                require(op.code != Code::SetActive && op.code != Code::DropIfActive, op.span,
                        "unelaborated cleanup");
            else
                require(op.code != Code::GuardedDrop && op.code != Code::EndParts, op.span,
                        "premature cleanup elaboration");
            if (body.stage == Stage::Built || block.reachable)
                verify_op(op, body, p);
        }
    }
    if (body.stage == Stage::Final)
        verify_cleanup(body, p);
}

std::string Body::dump(const Program &p) const {
    std::ostringstream out;
    out << "fn ";
    if (symbol)
        out << p.symbols[symbol].qualified;
    else if (destroyed)
        out << "destroy " << p.types[destroyed].name;
    else
        out << (role == Role::Startup ? "startup" : "shutdown");
    out << '\n';
    unsigned i = 0;
    for (auto &slot : places) {
        out << "  %" << i++ << " : " << p.types[slot.type].name;
        if (slot.symbol)
            out << ' ' << p.symbols[slot.symbol].name;
        if (slot.parent)
            out << " of %" << slot.parent.index;
        if (slot.flag)
            out << " +active_flag";
        out << '\n';
    }
    i = 0;
    for (auto &b : blocks) {
        out << "bb" << i++ << ":\n";
        auto format = [&](PlaceId v) {
            if (v)
                out << " %" << v.index;
        };
        for (auto &op : b.instructions) {
            out << "  " << names[static_cast<int>(op.code)];
            format(op.dest);
            format(op.left);
            format(op.right);
            if (op.symbol)
                out << ' ' << p.symbols[op.symbol].qualified;
            if (op.bits || op.code == Code::Value)
                out << ' ' << op.bits;
            if (!op.text.empty())
                out << ' ' << json_quote(op.text);
            for (auto arg : op.args)
                format(arg);
            if (!op.guards.empty()) {
                out << " if";
                for (auto guard : op.guards)
                    format(guard);
            }
            out << '\n';
        }
        out << "  " << ends[static_cast<int>(b.end.kind)];
        format(b.end.condition);
        if (b.end.kind == End::Switch) {
            for (auto &arm : b.end.arms) {
                out << " case";
                for (auto value : arm.values)
                    out << " " << value;
                out << " -> bb" << arm.target.index;
            }
            if (b.end.yes)
                out << " else -> bb" << b.end.yes.index;
        } else
            b.end.each_successor([&](BlockId to) { out << " bb" << to.index; });
        out << '\n';
    }
    return out.str();
}
std::string Unit::dump(const Program &p) const {
    std::string text;
    for (auto &b : bodies)
        text += b.dump(p);
    return text;
}
} // namespace huc::mir

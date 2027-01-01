#include "huc/common/Numbers.h"
#include "interp/Storage.h"
#include <algorithm>

namespace huc::interp {
namespace {
using namespace mir;
using namespace front;
struct Frame {
    const Body &body;
    Span call;
    std::vector<Slot> slots;
    BlockId pc{0};
    size_t next = 0;
    Span last;
    bool counted = false;
    // A relocatable result is a distinct logical object until handover.
    PlaceId caller_result;
    std::optional<Value> handed, pending_copy;
    Frame(const Body &b, Span site) : body(b), call(site), slots(b.places.size()) {}
    Slot &slot(PlaceId id) { return slots.at(id.index); }
    TypeId type(PlaceId id) const { return body.places[id].type; }
};

// Calls use an explicit stack. The only executable input is verified MIR.
// Compiler objects have independent lifetime and definite-write state.
class Machine {
    const Program &p;
    const Types &types;
    const Request &req;
    Memory memory;
    Diagnostics &d;
    Result result;
    std::deque<Frame> stack;
    // Only calls returning relocatable aggregates reserve a caller slot.
    // Frame slots have stable addresses until that call returns.
    struct Reservation {
        const Slot *destination;
        uint64_t size;
        SymbolId callee;
    };
    std::vector<Reservation> reservations;
    const Unit &unit;
    std::map<SymbolId, ObjectPtr> globals;
    std::map<std::string, ObjectPtr> literals;
    uint64_t allocated = 0;
    Execution local;
    Execution &execution;
    unsigned initial_depth;
    bool enter(SymbolId id, Span site) {
        if (execution.depth >= 512) {
            fail(D::err_eval_call_depth, site, {p.symbols[id].qualified});
            return false;
        }
        ++execution.depth;
        return true;
    }

    void fail(D id, Span where, std::vector<std::string> args = {}) {
        if (d.stopped())
            return;
        auto &e = d.report(id, where, std::move(args));
        unsigned n = 0;
        for (auto it = stack.rbegin(); it != stack.rend(); ++it, ++n) {
            if (stack.size() > 10 && n >= 5 && n + 5 < stack.size()) {
                if (n == 5)
                    e.note(D::note_frames, {}, {std::to_string(stack.size() - 10)});
                continue;
            }
            if (it->body.symbol && it->call)
                e.note(D::note_evaluation, it->call, {p.symbols[it->body.symbol].qualified});
        }
    }
    void unsupported(Span s, std::string name) {
        fail(D::err_eval_unsupported, s, {std::move(name)});
    }
    NumberFormat format(TypeId id) const {
        auto &t = types[id];
        return {unsigned(t.size * 8), t.is_signed, t.kind == Kind::Float};
    }
    ObjectPtr allocate(uint64_t size, Span site, bool zero = false) {
        if (size > req.max_bytes - allocated) {
            fail(D::err_eval_limit, site, {"storage byte", std::to_string(req.max_bytes)});
            return {};
        }
        allocated += size;
        return std::make_shared<Object>(Object{Value(size, zero), true, true, site});
    }
    // Reconstruct a known immutable value from the checker's target
    // data, without allocating or addressing a runtime global. Symbolic
    // functions are allowed. A relocation to program data is not.
    bool initialize(Value &out, uint64_t offset, const InitialData &data) {
        auto &type = types[data.type];
        if (offset > out.bytes.size() || type.size > out.bytes.size() - offset)
            return false;
        switch (data.kind) {
        case InitialData::Zero:
            return true;
        case InitialData::Unwritten:
            std::fill_n(out.written.begin() + offset, type.size, 0);
            return true;
        case InitialData::Scalar:
            if (type.pointer() && data.bits)
                return false;
            for (unsigned i = 0; i < type.size && i < 8; ++i)
                out.bytes[offset + i] = data.bits >> (8 * i);
            return true;
        case InitialData::String:
            if (!type.pointer())
                return false;
            out.pointers[offset] = {Pointer::Kind::String, {}, data.bits, data.bytes};
            return true;
        case InitialData::Symbol: {
            auto &symbol = p.symbols[data.symbol];
            if (!type.callable() || data.bits || symbol.kind != SymbolKind::Function)
                return false;
            Pointer target{Pointer::Kind::Function, {}, 0, symbol.qualified};
            target.function = data.symbol;
            target.object_type = symbol.type;
            out.pointers[offset] = std::move(target);
            return true;
        }
        case InitialData::Bytes:
            if (data.bytes.size() != type.size)
                return false;
            std::copy(data.bytes.begin(), data.bytes.end(), out.bytes.begin() + offset);
            return true;
        case InitialData::Repeat:
        case InitialData::Array:
            for (uint64_t i = 0; i < type.count; ++i) {
                poll(req.cancellation);
                auto &element = data.parts.at(data.kind == InitialData::Repeat ? 0 : i);
                if (!initialize(out, offset + i * types[type.element].size, element))
                    return false;
            }
            return true;
        case InitialData::Record: {
            if (memory.record(data.type))
                out.records[{offset, data.type}] = Lifetime::Live;
            auto &fields = p.symbols[data.symbol].initializers;
            for (size_t i = 0; i < fields.size(); ++i) {
                auto &component = data.parts.at(i);
                auto member = fields[i].field;
                if (!member) {
                    if (!initialize(out, offset, component))
                        return false;
                    continue;
                }
                auto &s = p.symbols[member];
                if (s.attrs.bits) {
                    if (component.symbolic())
                        return false;
                    out.set_field(offset * 8 + s.bit_offset, *s.attrs.bits, component.bits);
                } else if (!initialize(out, offset + s.bit_offset / 8, component))
                    return false;
            }
            if (type.dynamic)
                out.tables[offset] = data.type;
            return true;
        }
        }
        return false;
    }
    ObjectPtr storage(Frame &f, PlaceId id, Span site) {
        auto &s = f.slot(id);
        auto &v = f.body.places[id];
        if (!s.owner || v.parent) {
            s.object_type = v.type;
            if (v.storage == Storage::Result && id != f.body.result) {
                // A named [result] local is an alternate place for the
                // caller's return storage, including its subobject offset.
                if (!storage(f, f.body.result, site))
                    return {};
                s = f.slot(f.body.result);
                s.object_type = v.type;
            } else if (v.storage == Storage::Global) {
                auto &g = p.symbols[v.symbol];
                if (req.storage && !globals.contains(v.symbol)) {
                    if (auto backing = req.storage(v.symbol))
                        globals.emplace(v.symbol, std::move(backing));
                }
                if (auto it = globals.find(v.symbol); it != globals.end())
                    s.owner = it->second;
                else if (!g.mut && g.constant && p.initializers.contains(v.symbol)) {
                    auto &init = p.initializers.at(v.symbol);
                    auto ptr = allocate(types[v.type].size, site, true);
                    if (!ptr)
                        return {};
                    if (!initialize(ptr->value, 0, init)) {
                        fail(D::err_eval_runtime, site, {"access", g.qualified});
                        return {};
                    }
                    ptr->writable = false;
                    ptr->constant = v.symbol;
                    s.owner = globals[v.symbol] = ptr;
                } else {
                    fail(D::err_eval_runtime, site, {"access", g.qualified});
                    return {};
                }
            } else if (v.parent) {
                auto owner = storage(f, v.parent, site);
                if (!owner)
                    return {};
                auto &parent = f.slot(v.parent);
                s = parent.field(types, f.type(v.parent), v.symbol, v.type,
                                 v.symbol ? p.symbols[v.symbol].bit_offset / 8 : 0,
                                 types[v.type].size);
            } else if (v.storage == Storage::Projection) {
                fail(D::err_eval_inactive, site, {"access", f.body.name(p, id)});
                return {};
            } else
                s.owner = allocate(types[v.type].size, v.origin);
        }
        return s.owner;
    }
    bool valid(Frame &f, PlaceId id, Span site, bool write) {
        auto owner = storage(f, id, site);
        if (!owner)
            return false;
        auto &s = f.slot(id);
        auto &t = types[f.type(id)];
        if (!owner->live) {
            fail(D::err_eval_dangling, site, {write ? "write" : "read"});
            return false;
        }
        if (write && !owner->read_only_origin.empty()) {
            fail(D::err_state_read_only, site, {"write", owner->read_only_origin});
            return false;
        }
        if (write && !owner->writable) {
            fail(D::err_eval_access, site, {"write", f.body.name(p, id), t.name});
            return false;
        }
        auto size = std::min<uint64_t>(owner->value.bytes.size(), s.end);
        auto &place = f.body.places[id];
        auto width = place.bit_width ? (place.bit_width + place.first_bit + 7) / 8 : t.size;
        if (s.offset < s.begin || s.offset > size || width > size - s.offset) {
            fail(D::err_eval_bounds, site,
                 {write ? "write" : "read", std::to_string(s.offset), f.body.name(p, id)});
            return false;
        }
        if (!place.bit_width && s.offset % place.align) {
            fail(D::err_eval_alignment, site, {std::to_string(s.offset), t.name});
            return false;
        }
        if (owner->handover && !owner->handover->empty()) {
            fail(D::err_eval_handover, site, {*owner->handover});
            return false;
        }
        for (auto &r : reservations) {
            if (s.overlaps(*r.destination, width, r.size)) {
                fail(D::err_eval_result_access, site,
                     {write ? "write" : "read", p.symbols[r.callee].qualified});
                return false;
            }
        }
        if (auto old = memory.replaced(s, f.type(id)); old && (!write || old != f.type(id))) {
            fail(D::err_eval_derived_object, site, {f.body.name(p, id), types[old].name});
            return false;
        }
        auto &from = types[s.object_type];
        if (s.object_type && s.object_type != f.type(id) && t.size == 1 &&
            (from.pointer() || from.callable() || from.size != 1)) {
            fail(D::err_eval_representation, site, {from.name});
            return false;
        }
        if (!t.aggregate() && !t.pointer() && !t.callable()) {
            for (auto &[off, ref] : owner->value.pointers)
                if (s.offset < off + 8 && off < s.offset + t.size) {
                    fail(D::err_eval_representation, site, {"pointer"});
                    return false;
                }
        }
        return true;
    }
    bool whole(Frame &f, PlaceId id, Span site, bool drop = false, bool returning = false) {
        auto &s = f.slot(id);
        auto type = f.type(id);
        if (auto lost = memory.missing(s, type, drop)) {
            auto name = f.body.name(p, id);
            if (returning)
                fail(D::err_eval_result_empty, site,
                     {p.symbols[f.body.symbol].qualified, "return"});
            else if (drop)
                fail(D::err_eval_empty_drop, site, {name});
            else if (lost == type)
                fail(D::err_eval_inactive, site, {"read", name});
            else
                fail(D::err_eval_incomplete, site, {"read", name, types[lost].name});
            return false;
        }
        return true;
    }
    bool transfer(Frame &f, PlaceId id, Span site, Value &v) {
        auto type = f.type(id);
        if (auto pinned = memory.pinned(f.slot(id), type)) {
            fail(D::err_eval_payload, site, {f.body.name(p, id), types[pinned].name});
            return false;
        }
        if (!types[type].advanced)
            memory.basic_copy(v);
        return true;
    }
    bool select(Frame &f, PlaceId id, Span site) {
        if (memory.select(f.slot(id), f.type(id)))
            return true;
        fail(D::err_eval_inactive, site, {"store through", f.body.name(p, id)});
        return false;
    }
    Value read(Frame &f, PlaceId id, Span site) {
        if (d.stopped() || !valid(f, id, site, false) || !whole(f, id, site))
            return {};
        auto &t = types[f.type(id)];
        auto &place = f.body.places[id];
        if (place.bit_width) {
            auto &s = f.slot(id);
            auto bits =
                s.owner->value.field(s.offset * 8 + place.first_bit, place.bit_width, t.is_signed);
            if (!bits)
                fail(D::err_eval_unwritten, site, {f.body.name(p, id)});
            return Value::number(bits.value_or(0), t.size);
        }
        auto v = memory.snapshot(f.slot(id), t.size);
        if (!t.aggregate() && !v.initialized())
            fail(D::err_eval_unwritten, site, {f.body.name(p, id)});
        if (!v.pointers.empty() && !t.pointer() && !t.callable() && !t.aggregate())
            fail(D::err_eval_representation, site, {t.name});
        return v;
    }
    void write(Frame &f, PlaceId id, Value v, Span site) {
        if (!id || d.stopped() || !valid(f, id, site, true) || !select(f, id, site))
            return;
        auto &slot = f.slot(id);
        auto &dest = slot.owner->value;
        auto size = types[f.type(id)].size;
        if (size != v.bytes.size()) {
            unsupported(site, "storage conversion");
            return;
        }
        auto &place = f.body.places[id];
        if (place.bit_width)
            dest.set_field(slot.offset * 8 + place.first_bit, place.bit_width, v.bits());
        else
            memory.store(slot, std::move(v));
        if (req.capture && f.body.symbol == req.function && f.body.places[id].symbol == req.capture)
            result.value = memory.snapshot(slot, size);
        if (req.observe &&
            (f.body.places[id].symbol || f.body.places[id].storage == Storage::Projection ||
             f.body.places[id].parent))
            notify(f, Stop::Kind::Write, site, slot.owner);
    }

    ObjectPtr dereference(const Pointer &ptr, Span site) {
        if (ptr.kind == Pointer::Kind::String) {
            auto &owner = literals[ptr.text];
            if (!owner) {
                owner = allocate(ptr.text.size() + 1, site, true);
                if (!owner)
                    return {};
                owner->literal = ptr.text;
                std::copy(ptr.text.begin(), ptr.text.end(), owner->value.bytes.begin());
                owner->writable = false;
            }
            return owner;
        }
        if (ptr.kind == Pointer::Kind::Null) {
            fail(D::err_eval_null, site, {"access"});
            return {};
        }
        if (ptr.handover && !ptr.handover->empty()) {
            fail(D::err_eval_handover, site, {*ptr.handover});
            return {};
        }
        auto ref = ptr.object.lock();
        if (!ref || !ref->live) {
            fail(D::err_eval_dangling, site, {"access"});
            return {};
        }
        return ref;
    }
    bool exact_stride(const Pointer &v, TypeId element, Span site) {
        if (v.object_type && v.object_type != element && types.derived(v.object_type, element)) {
            fail(D::err_eval_base_stride, site, {types[element].name, types[v.object_type].name});
            return false;
        }
        return true;
    }
    Pointer advance(Pointer v, TargetNumber n, TypeId element, bool subtract, Span site) {
        auto stride = types[element].size;
        if (n.bits && !exact_stride(v, element, site))
            return {};
        auto base = dereference(v, site);
        if (!base)
            return {};
        auto u = n.convert({64, true, false}).value_or(n.bits);
        bool negative = n.format.is_signed && (u >> 63);
        auto magnitude = negative ? uint64_t(0) - u : u;
        bool back = negative != subtract;
        auto bound = std::min<uint64_t>(base->value.bytes.size(), v.end);
        if (v.offset < v.begin || v.offset > bound || !stride ||
            magnitude > (back ? v.offset - v.begin : bound - v.offset) / stride) {
            fail(D::err_eval_bounds, site, {"pointer step", n.str(), "allocation"});
            return {};
        }
        auto delta = magnitude * stride;
        v.offset = back ? v.offset - delta : v.offset + delta;
        return v;
    }

    void notify(Frame &f, Stop::Kind kind, Span site, const ObjectPtr &changed = {}) {
        if (!req.observe || !f.body.symbol)
            return;
        std::vector<Variable> vars;
        for (auto [sym, id] : f.body.bindings) {
            auto &s = f.slot(id);
            auto size = types[f.type(id)].size;
            if (!s.owner || !s.owner->live || s.offset > s.owner->value.bytes.size() ||
                size > s.owner->value.bytes.size() - s.offset)
                continue;
            if (!s.active && f.body.places[id].storage == Storage::Local &&
                kind != Stop::Kind::Write)
                continue;
            vars.push_back({sym, memory.snapshot(s, size)});
        }
        if (changed) {
            unsigned depth = 0;
            for (auto it = std::next(stack.rbegin()); it != stack.rend(); ++it) {
                if (!it->body.symbol || (req.wrapper && it->body.symbol == req.function))
                    continue;
                ++depth;
                for (auto [symbol, id] : it->body.bindings) {
                    auto &s = it->slot(id);
                    auto size = types[it->type(id)].size;
                    if (s.owner == changed && s.offset <= changed->value.bytes.size() &&
                        size <= changed->value.bytes.size() - s.offset)
                        vars.push_back({symbol, memory.snapshot(s, size), depth});
                }
            }
        }
        req.observe({kind, f.body.symbol, site, vars, result.steps});
    }

    void push(const Body &body, Span call, Slot dest, std::vector<Slot> args,
              bool counted = false) {
        if (body.stage != Stage::Final)
            throw CompilerError("interpreter", "expected final MIR", body.span);
        if (args.size() != body.params.size()) {
            unsupported(call, "indirect call with mismatched signature");
            return;
        }
        auto &f = stack.emplace_back(body, call);
        f.counted = counted;
        if (body.result)
            f.slot(body.result) = dest;
        for (size_t i = 0; i < args.size(); ++i)
            f.slot(body.params[i]) = args[i];
        notify(f, Stop::Kind::Enter, call);
    }
    void call(Frame &f, const Instruction &op) {
        auto id = op.symbol;
        int slot = op.slot;
        if (!id && slot < 0 && types[op.signature].slot()) {
            auto value = read(f, op.left, op.span).bits();
            if (!value) {
                fail(D::err_eval_null_call, op.span, {"virtual"});
                return;
            }
            slot = static_cast<int>((value - 1) / 8);
        }
        if (slot >= 0) {
            auto ptr = read(f, op.args.front(), op.span).address();
            auto receiver = dereference(ptr, op.span);
            if (!receiver)
                return;
            auto table = receiver->value.tables.find(ptr.offset);
            if (table == receiver->value.tables.end() ||
                size_t(slot) >= types[table->second].slots.size()) {
                fail(D::err_eval_inactive, op.span, {"dispatch through", "virtual table"});
                return;
            }
            id = types[table->second].slots[slot];
            if (!id) {
                fail(D::err_eval_panic, op.span);
                return;
            }
        }
        if (!id) {
            auto ptr = read(f, op.left, op.span).address();
            if (ptr.kind == Pointer::Kind::Null) {
                fail(D::err_eval_null_call, op.span, {"function"});
                return;
            }
            id = ptr.function;
            if (!id) {
                auto it = p.registry.find(ptr.text);
                if (it == p.registry.end()) {
                    unsupported(op.span, "unavailable callback");
                    return;
                }
                id = it->second;
            }
            auto original = ptr.object_type ? ptr.object_type : p.symbols[id].type;
            if (original != op.signature) {
                auto &from = types[original].signature;
                auto &to = types[op.signature].signature;
                auto compatible = [&](TypeId a, TypeId b) {
                    return a == b || (types[a].pointer() && types[b].pointer());
                };
                if (from.calling != to.calling || from.variadic != to.variadic ||
                    !compatible(from.result, to.result) ||
                    from.parameters.size() != to.parameters.size() ||
                    !std::equal(from.parameters.begin(), from.parameters.end(),
                                to.parameters.begin(), compatible)) {
                    fail(D::err_eval_call_type, op.span,
                         {types[op.signature].name, types[original].name});
                    return;
                }
            }
        }
        auto &sym = p.symbols[id];
        if (req.intrinsic)
            if (auto operation = req.intrinsic(id)) {
                std::vector<Value> arguments;
                for (auto arg : op.args)
                    arguments.push_back(read(f, arg, op.span));
                if (d.stopped())
                    return;
                auto value = (*operation)(arguments, op.span, d);
                if (op.dest && !d.stopped()) {
                    auto t = f.type(op.dest);
                    // Intrinsics return completed values, including the
                    // base of a compiler-created string view.
                    for (auto part = t; part && memory.record(part); part = types[part].base)
                        value.records[{0, part}] = Lifetime::Live;
                    write(f, op.dest, std::move(value), op.span);
                }
                return;
            }
        if (!enter(id, op.span))
            return;
        auto selected = req.prepare ? req.prepare(id, op.span) : unit.function(id);
        if (!selected) {
            fail(D::err_eval_body, op.span, {sym.qualified});
            return;
        }
        auto &body = *selected;
        if (body.params.size() != op.args.size()) {
            unsupported(op.span, "variadic foreign call");
            return;
        }
        std::vector<Slot> args;
        for (auto a : op.args) {
            auto param = body.params[args.size()];
            if (body.places[param].storage == Storage::Receiver) {
                auto ptr = read(f, a, op.span).address();
                auto obj = dereference(ptr, op.span);
                if (!obj || d.stopped())
                    return;
                args.push_back(Slot::through(obj, ptr));
            } else if (!types[f.type(a)].relocatable) {
                if (!valid(f, a, op.span, false) || !whole(f, a, op.span))
                    return;
                args.push_back(std::exchange(f.slot(a), Slot{}));
                args.back().active = true;
            } else {
                auto v = read(f, a, op.span);
                if (d.stopped() || !transfer(f, a, op.span, v))
                    return;
                auto owner = allocate(v.bytes.size(), op.span);
                if (!owner)
                    return;
                owner->value = std::move(v);
                args.push_back({owner, 0, true, 0, UINT64_MAX, f.type(a)});
                if (types[f.type(a)].aggregate()) {
                    handover(f, a);
                    auto old = std::exchange(f.slot(a), Slot{});
                    allocated -= old.owner->value.bytes.size();
                }
            }
        }
        // A relocatable aggregate is built separately. The original
        // destination is reserved from entry through the last cleanup.
        Slot dest;
        bool separate = false;
        if (op.dest) {
            if (!valid(f, op.dest, op.span, true))
                return;
            auto &t = types[f.type(op.dest)];
            separate = t.aggregate() && t.relocatable;
            if (!separate)
                dest = f.slot(op.dest);
        }
        if (d.stopped())
            return;
        push(body, op.span, std::move(dest), std::move(args), true);
        if (d.stopped())
            return;
        auto &callee = stack.back();
        if (separate) {
            callee.caller_result = op.dest;
            reservations.push_back({&f.slot(op.dest), types[f.type(op.dest)].size, body.symbol});
        }
        if (!body.params.empty() && body.places[body.params.front()].storage == Storage::Receiver) {
            auto self = body.params.front();
            bool init = p.definition(id).kind == syntax::Decl::Constructor;
            if (!valid(callee, self, op.span, init))
                return;
            if (init) {
                if (select(callee, self, op.span))
                    memory.built(callee.slot(self), callee.type(self));
            } else if (p.definition(id).kind == syntax::Decl::Copy)
                whole(callee, self, op.span);
            else if (!memory.selected(callee.slot(self)))
                fail(D::err_eval_inactive, op.span, {"use", "self"});
        }
    }
    void arithmetic(Frame &f, const Instruction &op) {
        auto a = read(f, op.left, op.span);
        auto out = f.type(op.dest);
        auto left = f.type(op.left);
        auto &t = types[out];
        auto set = [&](uint64_t bits) { write(f, op.dest, Value::number(bits, t.size), op.span); };
        if (d.stopped())
            return;
        TargetNumber x{a.bits(), format(left)};
        if (op.code == Code::Convert) {
            if (t.kind == Kind::Bool) {
                set(a.truth());
                return;
            }
            if (t.slot()) {
                set(a.bits());
                return;
            }
            if (t.pointer() || t.callable()) {
                if (a.bits() && a.pointers.empty())
                    unsupported(op.span, "integer to pointer conversion");
                else
                    write(f, op.dest, Value::pointer(a.address()), op.span);
                return;
            }
            if (!a.pointers.empty()) {
                fail(D::err_eval_address, op.span, {f.body.name(p, op.left)});
                return;
            }
            if (auto bits = x.convert(format(out))) {
                if (t.kind == Kind::Enum && !t.enumerators.contains(*bits))
                    fail(D::err_eval_enum, op.span, {x.str(), t.name});
                else
                    set(*bits);
            } else
                fail(D::err_eval_overflow, op.span, {"conversion", t.name});
            return;
        }
        Calculation value{};
        if (op.code == Code::Unary) {
            if (op.text == "!") {
                set(!a.truth());
                return;
            }
            value = x.unary(op.text);
        } else {
            auto b = read(f, op.right, op.span);
            if (d.stopped())
                return;
            auto right = f.type(op.right);
            TargetNumber y{b.bits(), format(right)};
            if (types[left].pointer() || types[left].callable() || types[right].pointer() ||
                types[right].callable()) {
                if (op.text == "==" || op.text == "!=") {
                    bool equal = types[left].slot() || types[right].slot()
                                     ? a.bits() == b.bits()
                                     : a.address() == b.address();
                    set(equal == (op.text == "=="));
                    return;
                }
                if (t.pointer() && (op.text == "+" || op.text == "-")) {
                    bool first = types[left].pointer();
                    auto ptr = advance((first ? a : b).address(), first ? y : x, t.element,
                                       op.text == "-", op.span);
                    write(f, op.dest, Value::pointer(ptr), op.span);
                    return;
                }
                if (types[left].pointer() && types[right].pointer()) {
                    auto l = a.address(), r = b.address();
                    auto storage = dereference(l, op.span);
                    if (!storage)
                        return;
                    auto other = dereference(r, op.span);
                    if (!other)
                        return;
                    if (storage != other) {
                        fail(D::err_eval_address, op.span, {f.body.name(p, op.left)});
                        return;
                    }
                    if (op.text == "-") {
                        auto element = types[left].element;
                        auto stride = types[element].size;
                        if (!exact_stride(l, element, op.span) ||
                            !exact_stride(r, element, op.span))
                            return;
                        auto bytes = std::max(l.offset, r.offset) - std::min(l.offset, r.offset);
                        auto limit = storage->value.bytes.size();
                        if (!stride || bytes % stride || l.begin != r.begin ||
                            std::min<uint64_t>(l.end, limit) != std::min<uint64_t>(r.end, limit)) {
                            fail(D::err_eval_address, op.span, {f.body.name(p, op.left)});
                            return;
                        }
                        auto distance = bytes / stride;
                        set(l.offset < r.offset ? uint64_t(0) - distance : distance);
                    } else if (op.text == "<")
                        set(l.offset < r.offset);
                    else if (op.text == "<=")
                        set(l.offset <= r.offset);
                    else if (op.text == ">")
                        set(l.offset > r.offset);
                    else if (op.text == ">=")
                        set(l.offset >= r.offset);
                    else
                        unsupported(op.span, "pointer comparison");
                    return;
                }
                unsupported(op.span, "this pointer operation");
                return;
            }
            value = x.binary(op.text, y);
            if (value.error == "invalid shift count") {
                fail(D::err_eval_shift, op.span, {y.str(), std::to_string(x.format.width)});
                return;
            }
        }
        if (value.error.empty())
            set(value.bits);
        else if (value.error == "zero integer divisor")
            fail(D::err_eval_zero_divisor, op.span, {op.text});
        else
            fail(D::err_eval_overflow, op.span, {op.text, types[left].name});
    }
    void handover(Frame &f, PlaceId id) {
        auto &owner = f.slot(id).owner;
        if (owner && owner->handover)
            *owner->handover = f.body.name(p, id);
    }
    bool retains(const Frame &f, PlaceId place) const {
        return req.retain && req.capture && f.body.symbol == req.function &&
               f.body.places[place].symbol == req.capture;
    }
    void execute(Frame &f, const Instruction &op) {
        auto dest = op.dest;
        auto a = op.left;
        auto site = op.span;
        if (op.volatile_access) {
            fail(D::err_eval_volatile, site);
            return;
        }
        switch (op.code) {
        case Code::BeginInit:
            if (valid(f, dest, site, true) && select(f, dest, site))
                memory.begin(f.slot(dest), f.type(dest));
            break;
        case Code::Observe:
            if (op.text == "return") {
                if (!valid(f, dest, site, false) || !whole(f, dest, site, false, true))
                    return;
                if (f.caller_result) {
                    auto value = read(f, dest, site);
                    if (d.stopped() || !transfer(f, dest, site, value))
                        return;
                    f.handed = std::move(value);
                    handover(f, dest);
                }
            } else if (op.text == "copy") {
                auto &ops = f.body.blocks[f.pc].instructions;
                if (f.next + 1 < ops.size() && ops[f.next + 1].code == Code::CommitCopy) {
                    f.pending_copy = read(f, dest, site);
                    memory.basic_copy(*f.pending_copy);
                } else if (valid(f, dest, site, false))
                    whole(f, dest, site);
            } else if (op.text == "read")
                read(f, dest, site);
            break;
        case Code::Live:
        case Code::BeginStore:
        case Code::CheckOwner:
        case Code::Conflict:
        case Code::EndParts:
        case Code::Use:
        case Code::Select:
            break;
        case Code::Activate: {
            auto &s = f.slot(dest);
            s.active = true;
            if (op.flag_only)
                break;
            if (req.capture && f.body.symbol == req.function &&
                f.body.places[dest].symbol == req.capture)
                result.value = read(f, dest, site);
            break;
        }
        case Code::Deactivate:
            f.slot(dest).active = false;
            break;
        case Code::Dead: {
            auto &s = f.slot(dest);
            if (s.owner && retains(f, dest)) {
                result.retained = std::move(s.owner);
                result.value = result.retained->value;
                break;
            }
            if (s.owner && f.body.places[dest].storage == Storage::Local &&
                !f.body.places[dest].parent) {
                s.owner->live = false;
                allocated -= s.owner->value.bytes.size();
                s.owner.reset();
            }
            break;
        }
        case Code::SetActive:
            f.slot(dest).active = op.bits;
            break;
        case Code::Zero:
            if (valid(f, dest, site, true))
                write(f, dest, Value(types[f.type(dest)].size, true), site);
            break;
        case Code::Value:
            write(f, dest, Value::number(op.bits, types[f.type(dest)].size), site);
            break;
        case Code::String:
            write(f, dest, Value::pointer({Pointer::Kind::String, {}, 0, op.text}), site);
            break;
        case Code::Function:
            if (types[f.type(dest)].slot())
                write(f, dest, Value::number(op.bits, types[f.type(dest)].size), site);
            else {
                Pointer target{Pointer::Kind::Function, {}, 0, p.symbols[op.symbol].qualified};
                target.function = op.symbol;
                target.object_type = f.type(dest);
                write(f, dest, Value::pointer(std::move(target)), site);
            }
            break;
        case Code::Unary:
        case Code::Binary:
        case Code::Convert:
            arithmetic(f, op);
            break;
        case Code::CommitCopy:
            write(f, dest, std::move(f.pending_copy.value()), site);
            f.pending_copy.reset();
            break;
        case Code::BitCast:
        case Code::Copy:
        case Code::Relocate: {
            bool move = op.code == Code::Relocate;
            if (move) {
                if (!storage(f, a, site) || !storage(f, dest, site))
                    return;
                auto &s = f.slot(a);
                if (!s.owner->read_only_origin.empty()) {
                    fail(D::err_state_read_only, site, {"relocate", s.owner->read_only_origin});
                    return;
                }
                if (s.overlaps(f.slot(dest), types[f.type(a)].size, types[f.type(dest)].size)) {
                    fail(D::err_eval_overlap, site, {"relocation"});
                    return;
                }
            }
            auto value = read(f, a, site);
            if (d.stopped())
                return;
            if (op.code == Code::BitCast && !value.initialized()) {
                fail(D::err_eval_unwritten, site, {f.body.name(p, a)});
                return;
            }
            if (!transfer(f, a, site, value))
                return;
            write(f, dest, std::move(value), site);
            if (move && !d.stopped()) {
                memory.end(f.slot(a), f.type(a));
                f.slot(a).active = false;
            }
            break;
        }
        case Code::Address:
            if (storage(f, a, site)) {
                if (auto global = f.slot(a).owner->constant) {
                    fail(D::err_eval_runtime, site,
                         {"take address of", p.symbols[global].qualified});
                    return;
                }
                auto ptr = f.slot(a).address();
                if (!ptr.object_type)
                    ptr.object_type = f.type(a);
                write(f, dest, Value::pointer(ptr), site);
            }
            break;
        case Code::Deref: {
            auto ptr = read(f, a, site).address();
            f.slot(dest) = Slot::through(dereference(ptr, site), ptr);
            break;
        }
        case Code::Field:
            if (storage(f, a, site)) {
                auto &parent = f.slot(a);
                auto &field = f.body.places[dest];
                auto width = field.bit_width ? (field.first_bit + field.bit_width + 7) / 8
                                             : types[f.type(dest)].size;
                f.slot(dest) =
                    parent.field(types, f.type(a), field.symbol, f.type(dest), op.bits, width);
            }
            break;
        case Code::Index: {
            Pointer ptr;
            if (op.bits)
                ptr = read(f, a, site).address();
            else if (storage(f, a, site)) {
                ptr = f.slot(a).address();
                ptr.begin = ptr.offset;
                ptr.end = std::min(ptr.end, ptr.offset + types[f.type(a)].size);
                ptr.object_type = f.type(dest);
            }
            auto n = read(f, op.right, site);
            if (d.stopped())
                return;
            ptr = advance(ptr, {n.bits(), format(f.type(op.right))}, f.type(dest), false, site);
            if (!d.stopped())
                f.slot(dest) = Slot::through(dereference(ptr, site), ptr);
            break;
        }
        case Code::Call:
            call(f, op);
            break;
        case Code::GuardedDrop:
            for (auto guard : op.guards)
                if (!f.slot(guard).active)
                    return;
            [[fallthrough]];
        case Code::Drop: {
            if (retains(f, dest))
                break;
            auto type = f.type(dest);
            if (!valid(f, dest, site, true) || !whole(f, dest, site, true))
                return;
            if (op.slot >= 0) {
                auto receiver = storage(f, dest, site);
                if (!receiver)
                    return;
                auto table = receiver->value.tables.find(f.slot(dest).offset);
                if (table == receiver->value.tables.end()) {
                    fail(D::err_eval_inactive, site, {"destroy", "virtual table"});
                    return;
                }
                type = table->second;
            }
            auto body = req.destructor ? req.destructor(type) : unit.destructor(type);
            if (!body) {
                unsupported(site, "destructor");
                return;
            }
            f.slot(dest).active = false;
            push(*body, site, {}, {f.slot(dest)});
            break;
        }
        case Code::SetTable:
        case Code::RestoreTable: {
            if (!valid(f, dest, site, true))
                return;
            auto &s = f.slot(dest);
            auto type = f.type(dest);
            if (op.code == Code::RestoreTable) {
                auto table = read(f, a, site);
                if (table.tables.empty()) {
                    fail(D::err_eval_inactive, site, {"restore", "table"});
                    return;
                }
                type = table.tables.begin()->second;
            }
            s.owner->value.tables[s.offset] = type;
            std::fill_n(s.owner->value.written.begin() + s.offset, 8, 0xff);
            break;
        }
        case Code::ReadTable: {
            if (!valid(f, a, site, false))
                return;
            auto &s = f.slot(a);
            auto it = s.owner->value.tables.find(s.offset);
            if (it == s.owner->value.tables.end()) {
                fail(D::err_eval_inactive, site, {"read", "table"});
                return;
            }
            Value v(8, true);
            v.tables[0] = it->second;
            write(f, dest, std::move(v), site);
            break;
        }
        case Code::DropIfActive:
            throw CompilerError("interpreter", "unelaborated cleanup", site);
        }
    }

    void finish(Frame &f, const Terminator &term) {
        auto jump = [&](BlockId pc) {
            f.pc = pc;
            f.next = 0;
            f.last = {};
        };
        switch (term.kind) {
        case End::Jump:
            jump(term.yes);
            return;
        case End::Branch: {
            auto v = read(f, term.condition, term.span);
            if (!d.stopped())
                jump(v.truth() ? term.yes : term.no);
            return;
        }
        case End::Switch: {
            auto n = read(f, term.condition, term.span);
            if (d.stopped())
                return;
            auto target = term.selected(n.bits());
            if (!target)
                fail(D::err_eval_panic, term.span);
            else
                jump(target);
            return;
        }
        case End::Return: {
            auto caller = f.caller_result;
            if (f.body.result && !f.handed) {
                auto id = f.body.result;
                if (!valid(f, id, term.span, false))
                    return;
                // A fieldwise copy builds directly into its result without
                // calling init on the enclosing record.
                if (p.symbols[f.body.symbol].attrs.fieldwise &&
                    p.definition(f.body.symbol).kind == syntax::Decl::Copy)
                    memory.built(f.slot(id), f.type(id));
                if (!whole(f, id, term.span, false, true))
                    return;
                if (caller || stack.size() == 1) {
                    auto value = read(f, id, term.span);
                    if (d.stopped() || !transfer(f, id, term.span, value))
                        return;
                    if (caller) {
                        f.handed = std::move(value);
                        handover(f, id);
                    } else
                        result.value = std::move(value);
                }
            }
            if (f.body.destroyed)
                memory.end(f.slot(f.body.params.front()), f.body.destroyed);
            if (req.returning && f.body.symbol)
                req.returning(f.body.symbol);
            notify(f, Stop::Kind::Leave, term.span);
            for (uint32_t i = 0; i < f.slots.size(); ++i) {
                auto &slot = f.slots[i];
                auto &place = f.body.places[PlaceId{i}];
                if (slot.owner && retains(f, PlaceId{i})) {
                    result.retained = std::move(slot.owner);
                    result.value = result.retained->value;
                    continue;
                }
                if (slot.owner &&
                    (place.storage == Storage::Parameter || place.storage == Storage::Temporary ||
                     place.storage == Storage::Argument || place.storage == Storage::Local)) {
                    slot.owner->live = false;
                    allocated -= slot.owner->value.bytes.size();
                }
            }
            if (f.counted)
                --execution.depth;
            auto handed = std::move(f.handed);
            auto call = f.call;
            if (caller) {
                reservations.pop_back();
                allocated -= f.slot(f.body.result).owner->value.bytes.size();
            }
            stack.pop_back();
            if (caller)
                write(stack.back(), caller, std::move(handed.value()), call);
            return;
        }
        case End::Unreachable:
            fail(D::err_eval_panic, term.span);
            return;
        default:
            throw CompilerError("interpreter", "unfinished MIR", term.span);
        }
    }

  public:
    Machine(const Program &program, const Unit &unit, const Request &request, Diagnostics &diag)
        : p(program), types(program.types), req(request), memory(program), d(diag), unit(unit),
          globals(req.globals), execution(req.execution ? *req.execution : local),
          initial_depth(execution.depth) {}
    ~Machine() { execution.depth = initial_depth; }
    Result execute() {
        auto body = unit.function(req.function);
        if (!body) {
            auto &s = p.symbols[req.function];
            fail(D::err_eval_body, s.span, {s.qualified});
            return {};
        }
        bool count = !req.wrapper && !req.active_entry;
        if (count && !enter(req.function, body->span))
            return {};
        push(*body, {}, {}, {}, count);
        while (!stack.empty() && !d.stopped()) {
            poll(req.cancellation);
            auto &f = stack.back();
            auto &b = f.body.blocks[f.pc];
            auto op = f.next < b.instructions.size() ? &b.instructions[f.next++] : nullptr;
            auto site = op ? op->span : b.end.span;
            if (execution.steps >= req.max_steps) {
                fail(D::err_eval_limit, site, {"instruction", std::to_string(req.max_steps)});
                break;
            }
            ++result.steps;
            ++execution.steps;
            if (site && site != f.last) {
                f.last = site;
                notify(f, Stop::Kind::Statement, site);
            }
            if (op)
                execute(f, *op);
            else
                finish(f, b.end);
        }
        if (!stack.empty())
            notify(stack.back(), Stop::Kind::Error, stack.back().last);
        return std::move(result);
    }
};
} // namespace
Result run(const front::Program &p, const mir::Unit &unit, const Request &req, Diagnostics &d) {
    return Machine(p, unit, req, d).execute();
}
} // namespace huc::interp

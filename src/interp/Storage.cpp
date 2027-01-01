#include "interp/Storage.h"
#include "llvm/Support/Endian.h"
#include "llvm/Support/MathExtras.h"
#include <algorithm>
#include <cstring>

namespace huc::interp {
using namespace front;

Pointer Slot::address() const {
    if (owner->literal)
        return {Pointer::Kind::String, {}, offset, *owner->literal, begin, end, object_type};
    // Only the small handover marker may outlast the storage. Never keep
    // an object alive through one of the pointers stored in its own bytes.
    if (!owner->handover)
        owner->handover = std::make_shared<std::string>();
    Pointer pointer{Pointer::Kind::Object, owner, offset, {}, begin, end, object_type};
    pointer.path = path;
    pointer.handover = owner->handover;
    return pointer;
}

Slot Slot::through(ObjectPtr owner, const Pointer &pointer) {
    return {std::move(owner), pointer.offset,      true,        pointer.begin,
            pointer.end,      pointer.object_type, pointer.path};
}

Slot Slot::field(const Types &types, TypeId parent, SymbolId member, TypeId type,
                 uint64_t displacement, uint64_t width) const {
    auto start = offset + displacement;
    Slot result{owner, start, active, start, std::min(end, start + width), type, path};
    if (types[parent].kind == Kind::Record && !types[parent].foreign)
        result.path = std::make_shared<Projection>(Subobject{offset, parent}, member, path);
    return result;
}

bool Slot::overlaps(const Slot &other, uint64_t width, uint64_t other_width) const {
    return owner && owner == other.owner && offset < other.offset + other_width &&
           other.offset < offset + width;
}

bool Memory::record(TypeId id) const {
    auto &t = types[id];
    return t.kind == Kind::Record && !t.foreign && !t.is_union;
}

// A derived structure may add no field. Then it has the place and the size of
// its base, but it lies around the base.
bool Memory::around(const Slot &s, TypeId type, Subobject part) const {
    return part.offset == s.offset && part.type != type && types.derived(part.type, type);
}

// Nothing but this object uses the storage.
bool Memory::entire(const Slot &s, TypeId type) const {
    return !s.offset && !s.path && types[type].size == s.owner->value.bytes.size() &&
           !around(s, type, {s.offset, s.object_type});
}

bool Memory::contains(const Slot &s, TypeId type, Subobject part) const {
    auto end = s.offset + types[type].size;
    if (part.offset < s.offset || part.offset > end || types[part.type].size > end - part.offset ||
        around(s, type, part))
        return false;
    if (types.derived(type, part.type))
        return true;
    // The way to a field names one structure of a hierarchy. Its bases and the
    // ones derived from it begin at the same place, and lie around it as well.
    for (auto step = s.path.get(); step; step = step->outer.get()) {
        auto parent = step->parent;
        if (part.offset == parent.offset &&
            (types.derived(part.type, parent.type) || types.derived(parent.type, part.type)))
            return false;
    }
    return true;
}

bool Memory::selected(const Slot &s) const {
    auto &v = s.owner->value;
    for (auto step = s.path.get(); step; step = step->outer.get()) {
        auto parent = step->parent;
        if (types[parent.type].native_union()) {
            auto it = v.members.find(parent);
            if (it == v.members.end() || it->second != step->member)
                return false;
        } else if (auto it = v.records.find(parent);
                   it == v.records.end() || it->second == Lifetime::Ended)
            return false;
    }
    return true;
}

bool Memory::intact(const Slot &s) const {
    auto &v = s.owner->value;
    for (auto step = s.path.get(); step; step = step->outer.get()) {
        if (types[step->parent.type].native_union()) {
            auto it = v.members.find(step->parent);
            if (it == v.members.end() || it->second != step->member)
                return false;
        } else if (auto it = v.records.find(step->parent);
                   it == v.records.end() || it->second != Lifetime::Live)
            return false;
    }
    return true;
}

TypeId Memory::replaced(const Slot &s, TypeId type) const {
    auto &records = s.owner->value.records;
    auto replaced = [&](Subobject part) {
        auto it = records.find(part);
        return it != records.end() && it->second == Lifetime::ReplacedBase;
    };
    if (replaced({s.offset, type}))
        return type;
    TypeId outermost;
    for (auto step = s.path.get(); step; step = step->outer.get())
        if (replaced(step->parent))
            outermost = step->parent.type;
    return outermost;
}

// A store selects outside-in. No other projection, including taking an
// address, starts a member. An array stays live across element stores.
bool Memory::select(const Slot &s, TypeId type) const {
    return !s.path || select(s, type, *s.path);
}
bool Memory::select(const Slot &s, TypeId type, const Projection &step) const {
    if (step.outer && !select(s, type, *step.outer))
        return false;
    auto &v = s.owner->value;
    auto parent = step.parent;
    if (!types[parent.type].native_union())
        return true;
    auto found = v.members.find(parent);
    if (found != v.members.end() && found->second == step.member)
        return true;
    auto target = p.symbols[step.member].type;
    auto base = target;
    while (types[base].kind == Kind::Array)
        base = types[base].element;
    if (record(base) && (s.offset != parent.offset || type != target))
        return false;
    Slot whole = s;
    whole.offset = parent.offset;
    whole.path = step.outer;
    clear(whole, parent.type);
    v.members[parent] = step.member;
    return true;
}

TypeId Memory::missing(const Value &v, Subobject part, bool cleanup) const {
    auto [offset, id] = part;
    auto &t = types[id];
    if (cleanup && !t.advanced)
        return {};
    if (t.kind == Kind::Array) {
        auto base = t.element;
        while (types[base].kind == Kind::Array)
            base = types[base].element;
        if (!record(base) && !types[base].native_union())
            return {};
        for (uint64_t i = 0; i < t.count; ++i) {
            auto at = offset + i * types[t.element].size;
            if (auto lost = missing(v, {at, t.element}, cleanup))
                return lost;
        }
    } else if (t.native_union()) {
        auto member = v.members.find(part);
        if (member != v.members.end())
            return missing(v, {offset, p.symbols[member->second].type}, cleanup);
    } else if (record(id)) {
        auto it = v.records.find(part);
        if (it == v.records.end() || it->second != Lifetime::Live)
            return id;
        if (t.base)
            if (auto lost = missing(v, {offset, t.base}, cleanup))
                return lost;
        for (auto field : t.fields) {
            auto &f = p.symbols[field];
            if (auto lost = missing(v, {offset + f.bit_offset / 8, f.type}, cleanup))
                return lost;
        }
    }
    return {};
}

TypeId Memory::missing(const Slot &s, TypeId type, bool cleanup) const {
    return missing(s.owner->value, {s.offset, type}, cleanup);
}

TypeId Memory::pinned(const Slot &s, TypeId type) const {
    if (types[type].advanced)
        for (auto &[part, state] : s.owner->value.records)
            if (state == Lifetime::Live && !types[part.type].relocatable && contains(s, type, part))
                return part.type;
    return {};
}

// Everything but the bytes. The maps are sorted by offset, and an object can
// hold thousands of entries.
void Memory::forget(const Slot &s, TypeId type) const {
    auto &v = s.owner->value;
    auto size = types[type].size;
    auto overlapping = [&](auto &entries) {
        auto it = entries.lower_bound(s.offset < 8 ? 0 : s.offset - 7);
        while (it != entries.end() && it->first < s.offset + size)
            it = entries.erase(it);
    };
    auto inside = [&](auto &entries) {
        auto it = entries.lower_bound(Subobject{s.offset, TypeId{0}});
        while (it != entries.end() && it->first.offset <= s.offset + size)
            it = contains(s, type, it->first) ? entries.erase(it) : std::next(it);
    };
    overlapping(v.pointers);
    overlapping(v.tables);
    inside(v.records);
    inside(v.members);
}

void Memory::clear(const Slot &s, TypeId type) const {
    auto &v = s.owner->value;
    std::fill_n(v.bytes.begin() + s.offset, types[type].size, 0);
    std::fill_n(v.written.begin() + s.offset, types[type].size, 0);
    forget(s, type);
}

void Memory::begin(const Slot &s, TypeId type) const {
    clear(s, type);
    if (record(type)) {
        auto &records = s.owner->value.records;
        records[{s.offset, type}] = Lifetime::Ended;
        // A plain base is rebuilt like a field. A virtual one takes the table
        // pointer, so the object around it is no longer of its own type.
        if (!types[type].dynamic)
            return;
        for (auto &[part, state] : records)
            if (state == Lifetime::Live && around(s, type, part))
                state = Lifetime::ReplacedBase;
        if (around(s, type, {s.offset, s.object_type}))
            records[{s.offset, s.object_type}] = Lifetime::ReplacedBase;
    }
}

void Memory::end(const Slot &s, TypeId type) const {
    clear(s, type);
    if (record(type))
        s.owner->value.records[{s.offset, type}] = Lifetime::Ended;
    if (s.path && types[s.path->parent.type].native_union() &&
        p.symbols[s.path->member].type == type)
        s.owner->value.members.erase(s.path->parent);
}

void Memory::built(const Slot &s, TypeId type) const {
    if (record(type))
        s.owner->value.records[{s.offset, type}] = Lifetime::Live;
}

Value Memory::snapshot(const Slot &s, TypeId type) const {
    auto &v = s.owner->value;
    if (entire(s, type))
        return v;
    auto size = types[type].size;
    Value out(size);
    std::copy_n(v.bytes.begin() + s.offset, size, out.bytes.begin());
    std::copy_n(v.written.begin() + s.offset, size, out.written.begin());
    for (auto &[i, ptr] : v.pointers)
        if (i >= s.offset && i + 8 <= s.offset + size)
            out.pointers.emplace(i - s.offset, ptr);
    for (auto &[i, table] : v.tables)
        if (i >= s.offset && i + 8 <= s.offset + size)
            out.tables.emplace(i - s.offset, table);
    for (auto &[part, state] : v.records)
        if (contains(s, type, part))
            out.records[{part.offset - s.offset, part.type}] = state;
    for (auto &[part, member] : v.members)
        if (contains(s, type, part))
            out.members[{part.offset - s.offset, part.type}] = member;
    return out;
}

void Memory::store(const Slot &s, TypeId type, Value value) const {
    auto &v = s.owner->value;
    if (entire(s, type)) {
        v = std::move(value);
        return;
    }
    clear(s, type);
    std::copy(value.bytes.begin(), value.bytes.end(), v.bytes.begin() + s.offset);
    std::copy(value.written.begin(), value.written.end(), v.written.begin() + s.offset);
    for (auto &[i, ptr] : value.pointers)
        v.pointers.insert_or_assign(i + s.offset, std::move(ptr));
    for (auto &[i, table] : value.tables)
        v.tables[i + s.offset] = table;
    for (auto &[part, state] : value.records)
        v.records[{part.offset + s.offset, part.type}] = state;
    for (auto &[part, member] : value.members)
        v.members[{part.offset + s.offset, part.type}] = member;
}

static uint64_t little(const uint8_t *from, uint64_t size) {
    uint64_t bits = 0;
    std::memcpy(&bits, from, size);
    return llvm::support::endian::byte_swap(bits, llvm::endianness::little);
}

Register Memory::load(const Slot &s, TypeId type) const {
    auto &v = s.owner->value;
    auto size = types[type].size;
    Register out{little(&v.bytes[s.offset], size)};
    out.written = little(&v.written[s.offset], size) == llvm::maskTrailingOnes<uint64_t>(size * 8);
    if (size == 8)
        if (auto it = v.pointers.find(s.offset); it != v.pointers.end())
            out.pointer = it->second;
    return out;
}

void Memory::store(const Slot &s, TypeId type, Register value) const {
    forget(s, type);
    auto &v = s.owner->value;
    auto size = types[type].size;
    auto bits = llvm::support::endian::byte_swap(value.bits, llvm::endianness::little);
    std::memcpy(&v.bytes[s.offset], &bits, size);
    std::memset(&v.written[s.offset], value.written ? 0xff : 0, size);
    if (value.pointer)
        v.pointers.emplace(s.offset, std::move(*value.pointer));
}

// A Basic copy transports bytes but cannot give the destination ownership
// of an Advanced object hidden in a native union or byte buffer.
void Memory::basic_copy(Value &v) const {
    std::erase_if(v.records, [&](auto &e) { return types[e.first.type].advanced; });
    std::erase_if(v.members, [&](auto &e) { return types[p.symbols[e.second].type].advanced; });
}
} // namespace huc::interp

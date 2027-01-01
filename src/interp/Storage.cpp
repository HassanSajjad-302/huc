#include "interp/Storage.h"
#include <algorithm>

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
        result.path.push_back({{offset, parent}, member});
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

bool Memory::contains(const Slot &s, uint64_t size, Subobject part) const {
    if (part.offset < s.offset || part.offset > s.offset + size ||
        types[part.type].size > s.offset + size - part.offset)
        return false;
    return std::none_of(s.path.begin(), s.path.end(),
                        [&](auto &step) { return step.parent == part; });
}

bool Memory::selected(const Slot &s) const {
    auto &v = s.owner->value;
    for (auto &[parent, member] : s.path) {
        if (types[parent.type].native_union()) {
            auto it = v.members.find(parent);
            if (it == v.members.end() || it->second != member)
                return false;
        } else if (auto it = v.records.find(parent);
                   it == v.records.end() || it->second == Lifetime::Ended)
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
    for (auto &step : s.path)
        if (replaced(step.parent))
            return step.parent.type;
    return {};
}

// A store selects outside-in. No other projection, including taking an
// address, starts a member. An array stays live across element stores.
bool Memory::select(const Slot &s, TypeId type) const {
    auto &v = s.owner->value;
    for (size_t i = 0; i < s.path.size(); ++i) {
        auto [parent, member] = s.path[i];
        if (!types[parent.type].native_union())
            continue;
        auto found = v.members.find(parent);
        if (found != v.members.end() && found->second == member)
            continue;
        auto target = p.symbols[member].type;
        auto base = target;
        while (types[base].kind == Kind::Array)
            base = types[base].element;
        if (record(base) && (s.offset != parent.offset || type != target))
            return false;
        Slot whole = s;
        whole.offset = parent.offset;
        whole.path.resize(i);
        clear(whole, types[parent.type].size);
        v.members[parent] = member;
    }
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
    if (!selected(s))
        return type;
    return missing(s.owner->value, {s.offset, type}, cleanup);
}

TypeId Memory::pinned(const Slot &s, TypeId type) const {
    if (types[type].advanced)
        for (auto &[part, state] : s.owner->value.records)
            if (state == Lifetime::Live && !types[part.type].relocatable &&
                contains(s, types[type].size, part))
                return part.type;
    return {};
}

void Memory::clear(const Slot &s, uint64_t size) const {
    auto &v = s.owner->value;
    std::fill_n(v.bytes.begin() + s.offset, size, 0);
    std::fill_n(v.written.begin() + s.offset, size, 0);
    auto overlaps = [&](auto &e) { return e.first < s.offset + size && e.first + 8 > s.offset; };
    std::erase_if(v.pointers, overlaps);
    std::erase_if(v.tables, overlaps);
    auto inside = [&](auto &e) { return contains(s, size, e.first); };
    std::erase_if(v.records, inside);
    std::erase_if(v.members, inside);
}

void Memory::begin(const Slot &s, TypeId type) const {
    clear(s, types[type].size);
    if (record(type)) {
        auto &records = s.owner->value.records;
        records[{s.offset, type}] = Lifetime::Ended;
        if (s.object_type && s.object_type != type && types.derived(s.object_type, type))
            records[{s.offset, s.object_type}] = Lifetime::ReplacedBase;
    }
}

void Memory::end(const Slot &s, TypeId type) const {
    clear(s, types[type].size);
    if (record(type))
        s.owner->value.records[{s.offset, type}] = Lifetime::Ended;
    if (!s.path.empty()) {
        auto &[parent, member] = s.path.back();
        if (types[parent.type].native_union() && p.symbols[member].type == type)
            s.owner->value.members.erase(parent);
    }
}

void Memory::built(const Slot &s, TypeId type) const {
    if (record(type))
        s.owner->value.records[{s.offset, type}] = Lifetime::Live;
}

Value Memory::snapshot(const Slot &s, uint64_t size) const {
    auto &v = s.owner->value;
    if (!s.offset && size == v.bytes.size() && s.path.empty())
        return v;
    Value out(size);
    std::copy_n(v.bytes.begin() + s.offset, size, out.bytes.begin());
    std::copy_n(v.written.begin() + s.offset, size, out.written.begin());
    for (auto &[i, ptr] : v.pointers)
        if (i >= s.offset && i + 8 <= s.offset + size)
            out.pointers.emplace(i - s.offset, ptr);
    for (auto &[i, type] : v.tables)
        if (i >= s.offset && i + 8 <= s.offset + size)
            out.tables.emplace(i - s.offset, type);
    for (auto &[part, state] : v.records)
        if (contains(s, size, part))
            out.records[{part.offset - s.offset, part.type}] = state;
    for (auto &[part, member] : v.members)
        if (contains(s, size, part))
            out.members[{part.offset - s.offset, part.type}] = member;
    return out;
}

void Memory::store(const Slot &s, Value value) const {
    auto &v = s.owner->value;
    if (!s.offset && value.bytes.size() == v.bytes.size() && s.path.empty()) {
        v = std::move(value);
        return;
    }
    clear(s, value.bytes.size());
    std::copy(value.bytes.begin(), value.bytes.end(), v.bytes.begin() + s.offset);
    std::copy(value.written.begin(), value.written.end(), v.written.begin() + s.offset);
    for (auto &[i, ptr] : value.pointers)
        v.pointers[i + s.offset] = std::move(ptr);
    for (auto &[i, type] : value.tables)
        v.tables[i + s.offset] = type;
    for (auto &[part, state] : value.records)
        v.records[{part.offset + s.offset, part.type}] = state;
    for (auto &[part, member] : value.members)
        v.members[{part.offset + s.offset, part.type}] = member;
}

// A Basic copy transports bytes but cannot give the destination ownership
// of an Advanced object hidden in a native union or byte buffer.
void Memory::basic_copy(Value &v) const {
    std::erase_if(v.records, [&](auto &e) { return types[e.first.type].advanced; });
    std::erase_if(v.members, [&](auto &e) { return types[p.symbols[e.second].type].advanced; });
}
} // namespace huc::interp

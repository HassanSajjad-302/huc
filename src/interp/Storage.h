#pragma once
#include "huc/interp/Interpreter.h"

namespace huc::interp {
using ObjectPtr = std::shared_ptr<Object>;

// A number or a pointer that has no storage. A null pointer is written and
// empty.
struct Register {
    uint64_t bits = 0;
    std::optional<PointerValue> pointer;
    bool written = false;
};

// A place in the interpreter holds a reference into an Object. Following
// a pointer or a field preserves the enclosing records and union choices.
struct Slot {
    ObjectPtr owner;
    uint64_t offset = 0;
    bool active = false;
    uint64_t begin = 0, end = UINT64_MAX;
    front::TypeId object_type;
    Path path;
    // A scalar of a frame stays here as long as nothing needs its storage.
    Register held;

    Pointer address() const;
    static Slot through(ObjectPtr, const Pointer &);
    Slot field(const front::Types &, front::TypeId parent, front::SymbolId member,
               front::TypeId type, uint64_t displacement, uint64_t width) const;
    bool overlaps(const Slot &, uint64_t width, uint64_t other_width) const;
};

// Operations on typed values in target storage. These do not consult a
// particular frame's cleanup flags. Every alias sees the same transitions.
class Memory {
    const front::Program &p;
    const front::Types &types;
    bool entire(const Slot &, front::TypeId) const;
    bool around(const Slot &, front::TypeId, Subobject) const;
    bool contains(const Slot &, front::TypeId, Subobject) const;
    void forget(const Slot &, front::TypeId) const;
    void clear(const Slot &, front::TypeId) const;
    bool select(const Slot &, front::TypeId, const Projection &) const;
    front::TypeId missing(const Value &, Subobject, bool cleanup) const;

  public:
    explicit Memory(const front::Program &program) : p(program), types(p.types) {}
    bool record(front::TypeId) const;
    bool selected(const Slot &) const;
    // Whether all objects around it are live, and unions hold the member on the way.
    bool intact(const Slot &) const;
    front::TypeId replaced(const Slot &, front::TypeId) const;
    bool select(const Slot &, front::TypeId) const;
    front::TypeId missing(const Slot &, front::TypeId, bool cleanup = false) const;
    front::TypeId pinned(const Slot &, front::TypeId) const;
    void begin(const Slot &, front::TypeId) const;
    void end(const Slot &, front::TypeId) const;
    void built(const Slot &, front::TypeId) const;
    Value snapshot(const Slot &, front::TypeId) const;
    void store(const Slot &, front::TypeId, Value) const;
    // Scalars of up to eight bytes.
    Register load(const Slot &, front::TypeId) const;
    void store(const Slot &, front::TypeId, Register) const;
    void basic_copy(Value &) const;
};
} // namespace huc::interp

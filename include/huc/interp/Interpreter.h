#pragma once
#include "huc/front/Mir.h"
#include <algorithm>
#include <functional>
#include <memory>

namespace huc::interp {
// Compiler objects have target bytes and symbolic references. A pointer
// never contains a host address and does not keep a dead frame alive.
struct Object;
// An enclosing record and its first field can start at the same byte.
// A union and its selected member can even have the same size.
struct Subobject {
    uint64_t offset;
    front::TypeId type;
    auto operator<=>(const Subobject &) const = default;
};
// The way from an object down to a part of it, the last step first. All parts
// behind one step share it.
struct Projection {
    Subobject parent;
    front::SymbolId member;
    std::shared_ptr<const Projection> outer;
};
using Path = std::shared_ptr<const Projection>;
enum class Lifetime { Live, Ended, ReplacedBase };
struct Pointer {
    enum class Kind { Null, Object, String, Function } kind = Kind::Null;
    std::weak_ptr<Object> object;
    uint64_t offset = 0;
    std::string text;
    // The array (or single subobject) in which arithmetic is valid.
    uint64_t begin = 0, end = UINT64_MAX;
    front::TypeId object_type;
    front::SymbolId function; // Original target, also for a method or a cast callback.
    // Member selection and handover govern access, never pointer equality.
    Path path;
    std::shared_ptr<const std::string> handover;
    bool operator==(const Pointer &) const;
    // The same place in a copy of the object.
    Pointer to(std::weak_ptr<Object> copy) const {
        auto moved = *this;
        moved.object = std::move(copy);
        return moved;
    }
};
// A pointer never changes after it was made, so copies of the value share it.
class PointerValue {
    std::shared_ptr<const Pointer> target_;

  public:
    PointerValue(Pointer p) : target_(std::make_shared<const Pointer>(std::move(p))) {}
    const Pointer &operator*() const { return *target_; }
    const Pointer *operator->() const { return target_.get(); }
    bool operator==(const PointerValue &other) const { return *target_ == *other.target_; }
};
struct Value {
    std::vector<uint8_t> bytes;
    // Per-byte masks keep neighboring bit-fields independent.
    std::vector<uint8_t> written;
    std::map<uint64_t, PointerValue> pointers;
    std::map<uint64_t, front::TypeId> tables;
    // These describe the value in storage. A MIR active flag describes
    // only which cleanup its frame owes.
    std::map<Subobject, Lifetime> records;
    std::map<Subobject, front::SymbolId> members;
    Value() = default;
    explicit Value(uint64_t size, bool initialized = false);
    static Value number(uint64_t bits, unsigned width);
    static Value pointer(PointerValue);
    const Pointer &address() const;
    uint64_t bits() const;
    std::optional<uint64_t> field(uint64_t bit_offset, unsigned width, bool sign) const;
    void set_field(uint64_t bit_offset, unsigned width, uint64_t bits);
    bool initialized() const;
    bool truth() const;
    std::string display(const front::Type &) const;
};
struct Object {
    Value value;
    bool writable = true;
    bool live = true;
    Span site;
    // An allocation is a sequence of typed slots. Active flags in a
    // particular frame do not determine the lifetime of these payloads.
    uint64_t allocation = 0;
    front::TypeId element;
    bool discarded = false; // An import replaced its owner. Nobody has to release it.
    uint64_t count = 0;
    std::shared_ptr<std::string> handover;
    std::string read_only_origin;
    front::SymbolId constant;
    std::optional<std::string> literal;
};
struct Variable {
    front::SymbolId symbol;
    Value value;
    unsigned caller = 0; // Number of visible calls above the current frame.
};
struct Stop {
    enum class Kind { Enter, Statement, Write, Leave, Error };
    Kind kind;
    front::SymbolId function;
    Span site;
    std::span<const Variable> variables;
    uint64_t steps = 0;
};

using Intrinsic = std::function<Value(std::span<const Value>, Span, Diagnostics &)>;
// One evaluation can cross the interpreter boundary during preparation,
// an intrinsic or cleanup. Calls and instructions share the same budget.
struct Execution {
    static constexpr unsigned max_depth = 512;
    uint64_t steps = 0;
    unsigned depth = 0;
    unsigned deepest = 0;

    bool enter() {
        if (depth >= max_depth)
            return false;
        deepest = std::max(deepest, ++depth);
        return true;
    }
};
struct Request {
    front::SymbolId function;
    // Return a chosen binding at the end of its initialization. This lets
    // preparation evaluate an expression with an inferred result type.
    front::SymbolId capture;
    // Transfer an initialized compiler binding out of the expression
    // harness. The caller owns the object, including its final cleanup.
    bool retain = false;
    std::map<front::SymbolId, std::shared_ptr<Object>> globals;
    std::stop_token cancellation;
    uint64_t max_steps = 1'000'000;
    uint64_t max_bytes = 64u << 20;
    Execution *execution = nullptr;
    bool active_entry = false; // Its caller already counted this activation.
    bool wrapper = false;      // An expression harness is not a user call.
    std::function<void(const Stop &)> observe;
    // Deferred calls can prepare more final MIR at the point of execution.
    // Only request bodies on the path taken by the interpreter.
    std::function<const mir::Body *(front::SymbolId, Span)> prepare;
    std::function<const mir::Body *(front::TypeId)> destructor;
    std::function<std::shared_ptr<Object>(front::SymbolId)> storage;
    std::function<void(front::SymbolId)> returning;
    std::function<const Intrinsic *(front::SymbolId)> intrinsic;
};
struct Result {
    Value value;
    uint64_t steps = 0;
    std::shared_ptr<Object> retained;
};
// A compilation can reuse decoded routines while it appends verified
// bodies. The program and existing bodies must remain stable for the
// lifetime of this evaluator. Use a separate evaluator per compilation.
class Evaluator {
  public:
    struct State;
    Evaluator(const front::Program &, const mir::Unit &);
    ~Evaluator();
    [[nodiscard]] Result run(const Request &, Diagnostics &);

  private:
    std::unique_ptr<State> state;
};

// One-shot evaluation leaves the caller's checked MIR untouched.
[[nodiscard]] Result run(const front::Program &, const mir::Unit &, const Request &, Diagnostics &);
} // namespace huc::interp

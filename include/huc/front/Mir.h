#pragma once
#include "huc/common/Numbers.h"
#include "huc/front/Program.h"
#include <deque>
#include <memory>

namespace huc::interp {
struct Routine;
}
namespace huc::mir {
using front::Program;
using front::SymbolId;
using front::TypeId;
using PlaceId = Id<struct PlaceTag>;
using BlockId = Id<struct BlockTag>;
enum class Stage { Built, Checked, Final };
enum class State : uint8_t { Absent = 0, Inactive = 1, Active = 2, MaybeActive = 3 };

enum class Storage { Local, Parameter, Receiver, Result, Temporary, Argument, Projection, Global };
struct Place {
    TypeId type;
    Storage storage;
    Span origin;
    SymbolId symbol;
    unsigned align = 1;
    bool tracked = false;
    bool fixed_once = false;
    bool flag = false;
    bool is_volatile = false;
    unsigned first_bit = 0;
    unsigned bit_width = 0;
    // A direct Advanced part has a stable identity across projections.
    // A missing symbol on such a place denotes the base subobject.
    PlaceId parent;
};

// A place that holds a number or a pointer, as the interpreter sees it.
struct Scalar {
    NumberFormat format{0}; // Also of a virtual slot. A pointer has the width 0.
    bool pointer = false;   // To data or to a function.
    bool local = false;     // It is not a part of something else.
    explicit operator bool() const { return format.width || pointer; }
};

enum class Code {
    Live,
    Use,
    Conflict,
    BeginStore,
    CheckOwner,
    Activate,
    Deactivate,
    SetActive,
    Dead,
    DropIfActive,
    Drop,
    GuardedDrop,
    Relocate,
    Copy,
    Value,
    String,
    Function,
    Zero,
    Unary,
    Binary,
    Convert,
    Address,
    Deref,
    Field,
    Index,
    Call,
    SetTable,
    ReadTable,
    RestoreTable,
    BitCast,
    Select,
    EndParts,
    BeginInit,
    Observe,
    // Store the Basic aggregate read by Observe immediately before BeginInit.
    CommitCopy
};

struct Instruction {
    Code code;
    Span span;
    PlaceId dest, left, right;
    SymbolId symbol;
    std::string text;
    uint64_t bits = 0;
    std::vector<PlaceId> args;
    TypeId signature;
    // For methods and drop_at the index is static but the table is dynamic.
    // A first-class slot instead has its encoded byte offset in 'left'.
    int slot = -1;
    bool volatile_access = false;
    bool flag_only = false;
    Span related;
    // All enclosing flags must permit a guarded cleanup.
    std::vector<PlaceId> guards;
    syntax::ExprId subscript;
};

enum class End { Open, Jump, Branch, Return, Unreachable, Fallthrough, Switch };
struct SwitchArm {
    BlockId target;
    std::vector<uint64_t> values;
    int likely = 0;
};
struct Terminator {
    End kind = End::Open;
    Span span;
    PlaceId condition;
    BlockId yes, no;
    int likely = 0;
    unsigned unroll = 0;
    // The source condition or switch selector. Synthetic branches have none.
    syntax::ExprId selector;
    // For a switch, yes is the explicit else edge (if any), likely
    // describes that edge, and each listed arm is a single successor.
    std::vector<SwitchArm> arms;
    // Destination of a branch or switch with a known selector.
    BlockId selected(uint64_t value) const;
    template <class F> void each_successor(F visit) const {
        if (yes)
            visit(yes);
        if (no)
            visit(no);
        for (auto &arm : arms)
            visit(arm.target);
    }
};
struct Block {
    std::vector<Instruction> instructions;
    Terminator end;
    // Checked MIR only, in increasing PlaceId order over tracked places.
    std::vector<State> incoming;
    bool reachable = false;
};
// The blocks where a statement begins and ends. A jump has no end. Each
// further round of a loop goes through its update block.
struct Extent {
    syntax::StmtId statement;
    BlockId begin, end, update;
};
enum class Role { Function, Destructor, Startup, Shutdown };
struct Body {
    Role role = Role::Function;
    SymbolId symbol;
    TypeId destroyed;
    Stage stage = Stage::Built;
    Table<PlaceId, Place> places;
    std::vector<Scalar> scalars; // Final MIR only, by place.
    // The interpreter makes this when it first runs the body.
    mutable std::shared_ptr<const interp::Routine> routine;
    Table<BlockId, Block> blocks;
    std::vector<PlaceId> params;
    PlaceId result;
    std::map<SymbolId, PlaceId> bindings;
    std::vector<Extent> statements;
    std::map<PlaceId, std::map<SymbolId, PlaceId>> parts;
    PlaceId part(const Program &, PlaceId owner, SymbolId field, Span);
    std::string name(const Program &, PlaceId) const;
    Span span;
    std::string dump(const Program &) const;
};
struct Unit {
    // Growing the unit must not copy earlier bodies. Their tables can throw on move.
    std::deque<Body> bodies;
    std::map<SymbolId, size_t> functions;
    std::map<TypeId, size_t> destructors;
    const Body *function(SymbolId id) const {
        auto it = functions.find(id);
        return it == functions.end() ? nullptr : &bodies.at(it->second);
    }
    const Body *destructor(TypeId type) const {
        auto it = destructors.find(type);
        return it == destructors.end() ? nullptr : &bodies.at(it->second);
    }
    std::string dump(const Program &) const;
};

// Incremental preparation uses the identical verified path as whole-unit lowering.
bool append_function(Unit &, Program &, SymbolId, const Sources &, Diagnostics &, std::stop_token);
bool append_destructor(Unit &, Program &, TypeId, const Sources &, Diagnostics &, std::stop_token);
Unit lower(Program &, const Sources &, Diagnostics &, std::stop_token cancel = {});
bool check(Body &, const Program &, Diagnostics &);
void elaborate(Body &, const Program &);
void verify(const Body &, const Program &);
bool check_lifetimes(const Body &, const Program &, const Sources &, Diagnostics &,
                     std::stop_token);
void check_inline_calls(const Unit &, const Program &, Diagnostics &);
} // namespace huc::mir

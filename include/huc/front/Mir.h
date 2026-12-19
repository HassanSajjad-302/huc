#pragma once
#include "huc/front/Program.h"

namespace huc::mir {
using front::Program;
using front::SymbolId;
using front::TypeId;
using PlaceId = Id<struct PlaceTag>;
using BlockId = Id<struct BlockTag>;
enum class Stage { Built, Checked, Final };
enum class State : uint8_t { Inactive = 1, Active = 2, MaybeActive = 3 };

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
    BitCast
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
    // For a switch, yes is the explicit else edge (if any), likely
    // describes that edge, and each listed arm is a single successor.
    std::vector<SwitchArm> arms;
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
    std::vector<State> incoming;
    bool reachable = false;
};
enum class Role { Function, Destructor, Startup, Shutdown };
struct Body {
    Role role = Role::Function;
    SymbolId symbol;
    TypeId destroyed;
    Stage stage = Stage::Built;
    Table<PlaceId, Place> places;
    Table<BlockId, Block> blocks;
    std::vector<PlaceId> params;
    PlaceId result;
    std::map<SymbolId, PlaceId> bindings;
    Span span;
    std::string dump(const Program &) const;
};
struct Unit {
    std::vector<Body> bodies;
    std::string dump(const Program &) const;
};

Unit lower(Program &, const Sources &, Diagnostics &, std::stop_token cancel = {});
bool check(Body &, const Program &, Diagnostics &);
void elaborate(Body &, const Program &);
void verify(const Body &, const Program &);
void check_inline_calls(const Unit &, const Program &, Diagnostics &);
} // namespace huc::mir

#pragma once
#include "huc/front/Mir.h"

namespace huc::interp {
enum class Sign : uint8_t {
    None,
    Add,
    Subtract,
    Multiply,
    Divide,
    Remainder,
    And,
    Or,
    Xor,
    Left,
    Right,
    Equal,
    Different,
    Less,
    LessEqual,
    Greater,
    GreaterEqual
};

// One thing to do. Scalars that nobody points to have steps of their own, and so do loads,
// stores and steps to a field where no check can fail. Any other step runs the instruction,
// which looks at everything and explains what is wrong.
struct Step {
    enum Kind : uint8_t {
        General,
        End,
        Copy,
        Load,
        Store,
        Field,
        Value,
        Clear,
        Binary,
        Not,
        Truth,
        Convert,
        Jump,
        Branch
    };
    Kind kind = General;
    Sign sign = Sign::None;
    NumberFormat format{0}; // Of the left side.
    mir::PlaceId dest, left, right;
    // A number, the mask of a result, or where to go on: in the lower half when the
    // condition holds. An instruction keeps its block and the next one in it.
    uint64_t bits = 0;
    const mir::Instruction *op = nullptr;
    const mir::Terminator *end = nullptr;
    Span span() const { return op ? op->span : end->span; }
};

// A final body without the marks that only the checks before it need. It is made when the
// function first runs.
struct Routine {
    std::vector<Step> steps;
    std::vector<uint32_t> starts; // By block.
    Routine(const mir::Body &, const front::Program &);
};

// Empty if there is no such result, or if it needs more than the bits.
std::optional<uint64_t> compute(Sign, NumberFormat, uint64_t left, uint64_t right);
} // namespace huc::interp

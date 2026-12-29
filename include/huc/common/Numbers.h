#pragma once
#include "llvm/ADT/APInt.h"
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace huc {
// Arbitrarily wide, signed mathematical integers. Bit operations see them
// in two's complement with an endless run of sign bits.
class Integer {
    llvm::APInt value_; // Signed, in the fewest bits.
    explicit Integer(const llvm::APInt &value);

  public:
    explicit Integer(std::string_view magnitude, int radix = 10);
    static Integer from_bits(uint64_t value, unsigned width, bool sign);
    std::string str() const;
    bool fits(unsigned bits, bool sign) const;
    uint64_t low_bits() const { return value_.sextOrTrunc(64).getZExtValue(); }
    bool is_zero() const { return value_.isZero(); }
    Integer negate() const;
    static constexpr unsigned max_shift = 127;
    Integer shift(std::string_view op, unsigned count) const;
    // `/` and `%` need a nonzero divisor.
    Integer apply(std::string_view op, const Integer &rhs) const;
    int compare(const Integer &rhs) const;
};
// Whether a comparison holds for values in this order: -1, 0 or 1.
bool holds(std::string_view comparison, int order);
std::optional<uint64_t> float_literal(std::string_view text, bool single);

// Typed scalar operations on target bits. No host floating point environment
// or C++ overflow behavior participates in translation.
struct NumberFormat {
    unsigned width;
    bool is_signed = false;
    bool floating = false;
};
struct Calculation {
    uint64_t bits;
    std::string_view error;
};
struct TargetNumber {
    uint64_t bits;
    NumberFormat format;
    std::string str() const;
    std::optional<uint64_t> convert(NumberFormat to) const;
    Calculation unary(std::string_view op) const;
    Calculation binary(std::string_view op, TargetNumber right) const;
};
} // namespace huc

#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace huc {
// Arbitrarily wide, signed mathematical integers, in canonical decimal form.
// The conversion boundary keeps LLVM implementation types out of language code.
class Integer {
    std::string digits_;

  public:
    explicit Integer(std::string_view magnitude, int radix = 10);
    static Integer from_bits(uint64_t value, unsigned width, bool sign);
    const std::string &str() const { return digits_; }
    bool fits(unsigned bits, bool sign) const;
    uint64_t low_bits() const;
    bool is_zero() const { return digits_ == "0"; }
    Integer negate() const;
    Integer apply(std::string_view op, const Integer &rhs) const;
};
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

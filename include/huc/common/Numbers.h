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
    const std::string &str() const { return digits_; }
    bool fits(unsigned bits, bool sign) const;
    uint64_t low_bits() const;
    bool is_zero() const { return digits_ == "0"; }
    Integer negate() const;
    Integer apply(std::string_view op, const Integer &rhs) const;
};
std::optional<uint64_t> float_literal(std::string_view text, bool single);
} // namespace huc

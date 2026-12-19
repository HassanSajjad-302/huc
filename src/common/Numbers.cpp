#include "huc/common/Numbers.h"
#include "llvm/ADT/APFloat.h"
#include "llvm/ADT/APSInt.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/Support/Error.h"
#include <stdexcept>

namespace huc {
namespace {
llvm::APInt parse(std::string_view text, unsigned base) {
    unsigned bits = llvm::APInt::getBitsNeeded(text, base) + 2;
    return llvm::APInt(bits, text, base);
}
std::string decimal(const llvm::APInt &value) {
    llvm::SmallString<32> text;
    value.toStringSigned(text);
    return text.str().str();
}
} // namespace
Integer::Integer(std::string_view value, int radix) : digits_(decimal(parse(value, radix))) {
}
Integer Integer::from_bits(uint64_t value, unsigned width, bool sign) {
    llvm::APInt n(width, value, false, true);
    return Integer(decimal(sign ? n : n.zext(width + 1)));
}
uint64_t Integer::low_bits() const {
    return parse(digits_, 10).sextOrTrunc(64).getZExtValue();
}
bool Integer::fits(unsigned bits, bool sign) const {
    auto n = parse(digits_, 10);
    return sign ? n.isSignedIntN(bits) : !n.isNegative() && n.isIntN(bits);
}
Integer Integer::negate() const {
    if (is_zero())
        return *this;
    return Integer(digits_[0] == '-' ? digits_.substr(1) : "-" + digits_);
}
Integer Integer::apply(std::string_view op, const Integer &other) const {
    auto a = parse(digits_, 10), b = parse(other.digits_, 10);
    unsigned width = op == "*" ? a.getBitWidth() + b.getBitWidth()
                               : std::max(a.getBitWidth(), b.getBitWidth()) + 1;
    a = a.sext(width);
    b = b.sext(width);
    if (op == "+")
        a += b;
    else if (op == "-")
        a -= b;
    else if (op == "*")
        a *= b;
    else if (op == "/" && !b.isZero())
        a = a.sdiv(b);
    else if (op == "%" && !b.isZero())
        a = a.srem(b);
    else
        throw std::domain_error("invalid exact integer operation");
    return Integer(decimal(a));
}
std::optional<uint64_t> float_literal(std::string_view text, bool single) {
    llvm::APFloat value(single ? llvm::APFloat::IEEEsingle() : llvm::APFloat::IEEEdouble());
    auto status = value.convertFromString(text, llvm::APFloat::rmNearestTiesToEven);
    if (!status) {
        llvm::consumeError(status.takeError());
        return {};
    }
    if (value.isInfinity() || value.isNaN())
        return {};
    return value.bitcastToAPInt().getZExtValue();
}
namespace {
const llvm::fltSemantics &semantics(unsigned width) {
    return width == 32 ? llvm::APFloat::IEEEsingle() : llvm::APFloat::IEEEdouble();
}
llvm::APSInt integer(TargetNumber n) {
    return llvm::APSInt(llvm::APInt(n.format.width, n.bits, false, true), !n.format.is_signed);
}
llvm::APFloat floating(TargetNumber n) {
    return llvm::APFloat(semantics(n.format.width), integer(n));
}
constexpr auto nearest = llvm::APFloat::rmNearestTiesToEven;
} // namespace

std::string TargetNumber::str() const {
    llvm::SmallString<32> text;
    if (format.floating)
        floating(*this).toString(text);
    else
        integer(*this).toString(text, 10);
    return text.str().str();
}

std::optional<uint64_t> TargetNumber::convert(NumberFormat to) const {
    if (!to.floating) {
        if (!format.floating)
            return integer(*this).extOrTrunc(to.width).getZExtValue();
        auto fp = floating(*this);
        llvm::APSInt result(to.width, !to.is_signed);
        bool exact;
        auto status = fp.convertToInteger(result, llvm::APFloat::rmTowardZero, &exact);
        if (status & llvm::APFloat::opInvalidOp)
            return {};
        return result.getZExtValue();
    }
    if (format.floating && format.width == to.width)
        return bits;
    llvm::APFloat result(semantics(to.width));
    if (format.floating) {
        result = floating(*this);
        bool loses;
        result.convert(semantics(to.width), nearest, &loses);
    } else
        result.convertFromAPInt(integer(*this), format.is_signed, nearest);
    return result.bitcastToAPInt().getZExtValue();
}

Calculation TargetNumber::unary(std::string_view op) const {
    if (op == "+")
        return {bits};
    if (format.floating && op == "-")
        return {bits ^ (uint64_t{1} << (format.width - 1))};
    auto n = integer(*this);
    if (op == "~")
        return {(~n).getZExtValue()};
    if (op != "-")
        throw std::domain_error("invalid unary number operation");
    if (format.is_signed && n.isMinSignedValue())
        return {0, "signed overflow"};
    return {(-n).getZExtValue()};
}

Calculation TargetNumber::binary(std::string_view op, TargetNumber right) const {
    if (format.floating) {
        auto a = floating(*this), b = floating(right);
        if (op == "+")
            a.add(b, nearest);
        else if (op == "-")
            a.subtract(b, nearest);
        else if (op == "*")
            a.multiply(b, nearest);
        else if (op == "/")
            a.divide(b, nearest);
        else if (op == "==")
            return {a == b};
        else if (op == "!=")
            return {a != b};
        else if (op == "<")
            return {a < b};
        else if (op == ">")
            return {a > b};
        else if (op == "<=")
            return {a <= b};
        else if (op == ">=")
            return {a >= b};
        else
            throw std::domain_error("invalid floating operation");
        return {a.bitcastToAPInt().getZExtValue()};
    }
    auto a = integer(*this), b = integer(right);
    // A comparison needs no common source type. The mathematical values
    // can span both signed and unsigned 64-bit domains.
    if (op == "==" || op == "!=" || op == "<" || op == "<=" || op == ">" || op == ">=") {
        auto order = llvm::APSInt::compareValues(a, b);
        if (op == "==")
            return {order == 0};
        if (op == "!=")
            return {order != 0};
        if (op == "<")
            return {order < 0};
        if (op == "<=")
            return {order <= 0};
        if (op == ">")
            return {order > 0};
        return {order >= 0};
    }
    if (op == "<<" || op == ">>") {
        if (b.isNegative() || b.getZExtValue() >= format.width)
            return {0, "invalid shift count"};
        auto amount = static_cast<unsigned>(b.getZExtValue());
        return {(op == "<<"         ? a.shl(amount)
                 : format.is_signed ? a.ashr(amount)
                                    : a.lshr(amount))
                    .getZExtValue()};
    }
    bool overflow = false;
    llvm::APInt result;
    if (op == "+")
        result = format.is_signed ? a.sadd_ov(b, overflow) : a + b;
    else if (op == "-")
        result = format.is_signed ? a.ssub_ov(b, overflow) : a - b;
    else if (op == "*")
        result = format.is_signed ? a.smul_ov(b, overflow) : a * b;
    else if (op == "/" || op == "%") {
        if (b.isZero())
            return {0, "zero integer divisor"};
        if (format.is_signed && a.isMinSignedValue() && b.isAllOnes())
            return {0, "signed overflow"};
        result = op == "/" ? a / b : a % b;
    } else if (op == "&")
        result = a & b;
    else if (op == "|")
        result = a | b;
    else if (op == "^")
        result = a ^ b;
    else
        throw std::domain_error("invalid integer operation");
    if (overflow)
        return {0, "signed overflow"};
    return {result.getZExtValue()};
}
} // namespace huc

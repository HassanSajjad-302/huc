#include "huc/common/Numbers.h"
#include "llvm/ADT/APFloat.h"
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
} // namespace huc

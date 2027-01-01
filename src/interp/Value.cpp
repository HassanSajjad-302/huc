#include "huc/common/Numbers.h"
#include "huc/interp/Interpreter.h"
#include <algorithm>

namespace huc::interp {
bool Pointer::operator==(const Pointer &other) const {
    if (kind == Kind::Function && other.kind == Kind::Function && function && other.function)
        return function == other.function;
    return kind == other.kind && offset == other.offset && text == other.text &&
           !object.owner_before(other.object) && !other.object.owner_before(object);
}
Value::Value(uint64_t size, bool initialized) : bytes(size), written(size, initialized ? 0xff : 0) {
}
Value Value::number(uint64_t bits, unsigned width) {
    Value v(width, true);
    for (unsigned i = 0; i < width && i < 8; ++i)
        v.bytes[i] = bits >> (i * 8);
    return v;
}
Value Value::pointer(PointerValue p) {
    Value v(8, true);
    if (p->kind != Pointer::Kind::Null)
        v.pointers.emplace(0, std::move(p));
    return v;
}
const Pointer &Value::address() const {
    static const Pointer null;
    auto it = pointers.find(0);
    return it == pointers.end() ? null : *it->second;
}
uint64_t Value::bits() const {
    uint64_t bits = 0;
    for (size_t i = 0; i < bytes.size() && i < 8; ++i)
        bits |= uint64_t(bytes[i]) << (i * 8);
    return bits;
}
std::optional<uint64_t> Value::field(uint64_t offset, unsigned width, bool sign) const {
    if (!width || width > 64 || offset > 8 * bytes.size() || width > 8 * bytes.size() - offset)
        return {};
    uint64_t result = 0;
    for (unsigned i = 0; i < width; ++i) {
        auto j = (offset + i) / 8;
        auto mask = uint8_t(1u << ((offset + i) % 8));
        if (!(written[j] & mask))
            return {};
        if (bytes[j] & mask)
            result |= uint64_t{1} << i;
    }
    if (sign && width < 64 && (result & (uint64_t{1} << (width - 1))))
        result |= UINT64_MAX << width;
    return result;
}
void Value::set_field(uint64_t offset, unsigned width, uint64_t value) {
    for (unsigned i = 0; i < width; ++i) {
        auto j = (offset + i) / 8;
        auto mask = uint8_t(1u << ((offset + i) % 8));
        if (value & (uint64_t{1} << i))
            bytes.at(j) |= mask;
        else
            bytes.at(j) &= ~mask;
        written.at(j) |= mask;
    }
}
bool Value::initialized() const {
    return std::all_of(written.begin(), written.end(), [](auto mask) { return mask == 0xff; });
}
bool Value::truth() const {
    return bits() != 0 || !pointers.empty();
}
std::string Value::display(const front::Type &type) const {
    if (!initialized())
        return "<unwritten>";
    if (type.slot())
        return bits() ? "<virtual slot " + std::to_string((bits() - 1) / 8) + ">" : "null";
    if (type.pointer() || type.callable()) {
        auto &p = address();
        switch (p.kind) {
        case Pointer::Kind::Null:
            return "null";
        case Pointer::Kind::Object:
            return p.object.expired() ? "<expired>" : "<object>+" + std::to_string(p.offset);
        case Pointer::Kind::String:
            return json_quote(p.text) + (p.offset ? "+" + std::to_string(p.offset) : "");
        case Pointer::Kind::Function:
            return p.text;
        }
    }
    if (type.kind == front::Kind::Bool)
        return bits() ? "true" : "false";
    if (type.aggregate())
        return type.name + " {" + std::to_string(bytes.size()) + " bytes}";
    if (!type.size || type.size > 8)
        return type.name;
    return TargetNumber{bits(),
                        {unsigned(type.size * 8), type.is_signed, type.kind == front::Kind::Float}}
        .str();
}
} // namespace huc::interp

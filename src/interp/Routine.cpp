#include "interp/Routine.h"
#include "llvm/ADT/StringSwitch.h"
#include "llvm/Support/MathExtras.h"
#include <algorithm>

namespace huc::interp {
using namespace mir;
using front::Kind;

static Sign sign_of(const std::string &text) {
    return llvm::StringSwitch<Sign>(text)
        .Case("+", Sign::Add)
        .Case("-", Sign::Subtract)
        .Case("*", Sign::Multiply)
        .Case("/", Sign::Divide)
        .Case("%", Sign::Remainder)
        .Case("&", Sign::And)
        .Case("|", Sign::Or)
        .Case("^", Sign::Xor)
        .Case("<<", Sign::Left)
        .Case(">>", Sign::Right)
        .Case("==", Sign::Equal)
        .Case("!=", Sign::Different)
        .Case("<", Sign::Less)
        .Case("<=", Sign::LessEqual)
        .Case(">", Sign::Greater)
        .Case(">=", Sign::GreaterEqual)
        .Default(Sign::None);
}

std::optional<uint64_t> compute(Sign sign, NumberFormat t, uint64_t a, uint64_t b) {
    auto mask = llvm::maskTrailingOnes<uint64_t>(t.width);
    auto x = llvm::SignExtend64(a, t.width), y = llvm::SignExtend64(b, t.width);
    int64_t exact = 0;
    auto wrap = [&](bool overflow, uint64_t bits) -> std::optional<uint64_t> {
        if (t.is_signed && (overflow || !llvm::isIntN(t.width, exact)))
            return {};
        return bits & mask;
    };
    bool less = t.is_signed ? x < y : a < b;
    switch (sign) {
    case Sign::None:
        return {};
    case Sign::Add:
        return wrap(llvm::AddOverflow(x, y, exact), a + b);
    case Sign::Subtract:
        return wrap(llvm::SubOverflow(x, y, exact), a - b);
    case Sign::Multiply:
        return wrap(llvm::MulOverflow(x, y, exact), a * b);
    case Sign::Divide:
    case Sign::Remainder:
        if (!b || (t.is_signed && y == -1))
            return {};
        if (sign == Sign::Divide)
            return (t.is_signed ? uint64_t(x / y) : a / b) & mask;
        return (t.is_signed ? uint64_t(x % y) : a % b) & mask;
    case Sign::And:
        return a & b;
    case Sign::Or:
        return a | b;
    case Sign::Xor:
        return a ^ b;
    case Sign::Left:
    case Sign::Right:
        if (b >= t.width)
            return {};
        if (sign == Sign::Left)
            return (a << b) & mask;
        return (t.is_signed ? uint64_t(x >> b) : a >> b) & mask;
    case Sign::Equal:
        return a == b;
    case Sign::Different:
        return a != b;
    case Sign::Less:
        return less;
    case Sign::LessEqual:
        return less || a == b;
    case Sign::Greater:
        return !less && a != b;
    case Sign::GreaterEqual:
        return !less;
    }
    return {};
}

static Scalar scalar_in(const Body &body, PlaceId id, const front::Program &p) {
    auto &place = body.places[id];
    auto &type = p.types[place.type];
    bool number = type.numeric() || type.kind == front::Kind::Bool ||
                  type.kind == front::Kind::Enum || type.slot();
    bool pointer = !number && (type.pointer() || type.callable());
    if (!pointer && !number)
        return {};
    bool own = place.storage == Storage::Local || place.storage == Storage::Parameter ||
               place.storage == Storage::Temporary || place.storage == Storage::Argument ||
               place.storage == Storage::Result;
    NumberFormat format{number ? unsigned(type.size * 8) : 0, type.is_signed,
                        type.kind == front::Kind::Float};
    return {format, pointer, own && !place.parent && !place.bit_width && !place.is_volatile};
}

Routine::Routine(const Body &body, const front::Program &p) : body(body) {
    scalars.reserve(body.places.size());
    for (uint32_t i = 0; i < body.places.size(); ++i)
        scalars.push_back(scalar_in(body, PlaceId{i}, p));
}

void Routine::decode(const front::Program &p) {
    starts.resize(body.blocks.size());
    auto scalar = [&](PlaceId id) -> const Scalar & { return scalars[id.index]; };
    auto local = [&](PlaceId id) { return id && scalar(id).local; };
    auto whole = [&](PlaceId id) {
        auto &format = scalar(id).format;
        return local(id) && format.width && !format.floating;
    };
    auto stored = [&](PlaceId id) {
        auto &place = body.places[id];
        return scalar(id) && place.storage == Storage::Projection && !place.parent &&
               !place.bit_width;
    };
    auto guarded = [&](auto &self, PlaceId id) -> bool {
        auto parts = body.parts.find(id);
        return body.places[id].flag ||
               (parts != body.parts.end() &&
                std::any_of(parts->second.begin(), parts->second.end(),
                            [&](auto &part) { return self(self, part.second); }));
    };
    auto add = [&](const Instruction &op, uint64_t place) {
        Step step{.dest = op.dest, .left = op.left, .right = op.right, .bits = place, .op = &op};
        switch (op.code) {
        case Code::Use:
        case Code::Select:
            return;
        case Code::Live:
        case Code::EndParts:
            // Only a guarded cleanup asks whether an owner or a part is there.
            if (!guarded(guarded, op.dest))
                return;
            break;
        case Code::Activate:
        case Code::Deactivate:
            // Only the cleanup of an owner asks for this.
            if (local(op.dest))
                return;
            break;
        case Code::Dead:
        case Code::BeginInit:
            if (local(op.dest))
                step.kind = Step::Clear;
            break;
        case Code::Value:
        case Code::Zero:
            if (local(op.dest)) {
                step.kind = Step::Value;
                step.bits =
                    op.code == Code::Zero ? 0 : op.bits & p.types[body.places[op.dest].type].mask();
            }
            break;
        case Code::Copy:
            if (local(op.dest) && local(op.left))
                step.kind = Step::Copy;
            else if (local(op.dest) && stored(op.left))
                step.kind = Step::Load;
            else if (stored(op.dest) && local(op.left))
                step.kind = Step::Store;
            break;
        case Code::Field:
            if (!body.places[op.left].parent && !body.places[op.dest].bit_width)
                step.kind = Step::Field;
            break;
        case Code::Binary: {
            if (!whole(op.dest) || !whole(op.left) || !whole(op.right))
                break;
            auto &a = scalar(op.left).format, &b = scalar(op.right).format;
            step.sign = sign_of(op.text);
            // A negative count of a shift is a very large one without its sign.
            bool shift = step.sign == Sign::Left || step.sign == Sign::Right;
            if (step.sign != Sign::None &&
                (shift || (a.width == b.width && a.is_signed == b.is_signed))) {
                step.kind = Step::Binary;
                step.format = a;
            }
            break;
        }
        case Code::Unary:
            if (op.text == "!" && whole(op.dest) && whole(op.left))
                step.kind = Step::Not;
            break;
        case Code::Convert: {
            if (!whole(op.dest) || !whole(op.left))
                break;
            auto &to = p.types[body.places[op.dest].type];
            if (to.kind == Kind::Enum || to.slot())
                break;
            step.kind = to.kind == Kind::Bool ? Step::Truth : Step::Convert;
            step.format = scalar(op.left).format;
            step.bits = to.mask();
            break;
        }
        default:
            break;
        }
        if (op.volatile_access) {
            step.kind = Step::General;
            step.bits = place;
        }
        steps.push_back(step);
    };
    // A jump to a block that has no place yet needs no step.
    std::vector<bool> placed(body.blocks.size());
    std::vector<size_t> targets; // Steps whose bits name blocks.
    for (uint32_t first = 0; first < body.blocks.size(); ++first) {
        for (BlockId next{first}; !placed[next.index];) {
            placed[next.index] = true;
            starts[next.index] = steps.size();
            auto &block = body.blocks[next];
            for (size_t i = 0; i < block.instructions.size(); ++i)
                add(block.instructions[i], uint64_t(next.index) << 32 | (i + 1));
            auto &end = block.end;
            if (end.kind == mir::End::Jump && !placed[end.yes.index]) {
                next = end.yes;
                continue;
            }
            Step step{.kind = Step::End, .left = end.condition, .end = &end};
            if (end.kind == mir::End::Jump)
                step.kind = Step::Jump;
            else if (end.kind == mir::End::Branch && local(end.condition))
                step.kind = Step::Branch;
            if (step.kind != Step::End) {
                auto no = step.kind == Step::Branch ? end.no : end.yes;
                step.bits = uint64_t(no.index) << 32 | end.yes.index;
                targets.push_back(steps.size());
            }
            steps.push_back(step);
        }
    }
    for (auto at : targets) {
        auto &bits = steps[at].bits;
        bits = uint64_t(starts[bits >> 32]) << 32 | starts[uint32_t(bits)];
    }
}
} // namespace huc::interp

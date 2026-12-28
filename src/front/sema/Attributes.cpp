#include "front/sema/Checker.h"
#include <algorithm>
#include <bit>

namespace huc::front {
namespace {
constexpr auto flag(On target) {
    return 1u << static_cast<unsigned>(target);
}
struct Spec {
    std::string_view name;
    unsigned targets;
    bool Attributes::*value = nullptr;
    unsigned Attributes::*number = nullptr;
};
constexpr auto structure = flag(On::Structure), fn = flag(On::Function);
constexpr auto functions = fn | flag(On::Init) | flag(On::Copy) | flag(On::Drop);
constexpr auto bindings = flag(On::Local) | flag(On::Field) | flag(On::Global);
constexpr auto control = flag(On::Loop) | flag(On::Branch);
constexpr Spec specs[] = {
    {"nocopy", structure, &Attributes::nocopy},
    {"norelocate", structure, &Attributes::norelocate},
    {"base", structure, &Attributes::base},
    {"virtual", structure | fn | flag(On::Drop) | flag(On::FunctionType), &Attributes::virtual_},
    {"abstract", fn, &Attributes::abstract},
    {"override", fn, &Attributes::override_},
    {"fieldwise", flag(On::Init) | flag(On::Copy), &Attributes::fieldwise},
    {"result", flag(On::Local), &Attributes::result},
    {"noinit", bindings, &Attributes::noinit},
    {"noalias", flag(On::Parameter), &Attributes::noalias},
    {"export", fn, &Attributes::exported},
    {"inline", functions, &Attributes::inline_},
    {"noinline", functions, &Attributes::noinline},
    {"cold", functions, &Attributes::cold},
    {"likely", control, &Attributes::likely},
    {"unlikely", control, &Attributes::unlikely},
    {"align", bindings | structure | flag(On::Union), nullptr, &Attributes::align},
    {"pack", structure, nullptr, &Attributes::pack},
    {"unroll", flag(On::Loop), nullptr, &Attributes::unroll},
    {"bits", flag(On::Field)},
    {"callconv", fn | flag(On::FunctionType)},
    {"launch_bounds", fn}};
constexpr const char *roles[] = {"structure",     "function", "init",  "copy",   "drop",
                                 "function type", "field",    "local", "global", "parameter",
                                 "branch",        "loop",     "union"};
} // namespace
Attributes Checker::attributes(const syntax::Attributes &list, On on) {
    if (d.stopped())
        return {};
    Attributes out;
    std::map<std::string, Span> used;
    for (auto &a : list) {
        auto &key = a.name.text;
        auto spec = std::find_if(std::begin(specs), std::end(specs),
                                 [&](auto &s) { return s.name == key; });
        if (spec == std::end(specs)) {
            d.report(D::err_unknown_attribute, a.span, {key});
            return out;
        }
        if (!(spec->targets & flag(on))) {
            d.report(D::err_attribute_target, a.span, {key, roles[static_cast<int>(on)]});
            return out;
        }
        auto [prev, ok] = used.emplace(key, a.span);
        if (!ok) {
            d.report(D::err_attribute_conflict, a.span, {key, key})
                .note(D::note_source, prev->second);
            return out;
        }
        auto invalid = [&](std::string expected) {
            d.report(D::err_attribute_argument, a.span, {key, expected, text(a.span)});
        };
        if (spec->value) {
            if (a.parentheses)
                invalid("no arguments");
            out.*(spec->value) = true;
            continue;
        }
        if (key == "launch_bounds") {
            if (a.args.empty() || a.args.size() > 3)
                invalid("one to three integer arguments");
            continue;
        }
        if (a.args.size() != 1) {
            invalid("one argument");
            return out;
        }
        auto &arg = a.args.front().text;
        if (key == "callconv") {
            if (arg == "gpu_kernel" && on == On::Function)
                out.kernel = true;
            else if (arg == "c")
                out.calling = Convention::C;
            else
                invalid("a supported convention");
            continue;
        }
        auto n = syntax::parse_number(arg);
        if (!n.valid || n.floating) {
            invalid("an integer literal");
            return out;
        }
        Integer value(n.digits, n.base);
        if (!n.suffix.empty()) {
            auto kind = types.named(n.suffix);
            if (kind && !value.fits(types[kind].size * 8, types[kind].is_signed)) {
                d.report(D::err_literal_range, a.args.front().span,
                         {value.str(), types[kind].name});
                return out;
            }
        }
        if (!value.fits(32, false)) {
            invalid("a 32-bit unsigned integer");
            return out;
        }
        auto size = static_cast<unsigned>(value.low_bits());
        if (key == "bits") {
            out.bits = size;
            continue;
        }
        if (key == "unroll" ? size == 0 : !std::has_single_bit(size) || size > (1u << 28)) {
            invalid(key == "unroll" ? "a positive count" : "a supported power of two");
            return out;
        }
        out.*(spec->number) = size;
    }
    auto conflict = [&](const char *first, const char *second) {
        if (used.contains(first) && used.contains(second))
            d.report(D::err_attribute_conflict, used[second], {second, first})
                .note(D::note_source, used[first]);
    };
    conflict("inline", "noinline");
    conflict("likely", "unlikely");
    conflict("align", "bits");
    conflict("result", "align");
    conflict("override", "virtual");
    conflict("override", "abstract");
    conflict("abstract", "virtual");
    conflict("base", "virtual");
    if (on == On::FunctionType) {
        conflict("virtual", "callconv");
        if (out.virtual_)
            out.calling = Convention::Slot;
    }
    if (used.contains("launch_bounds") && !out.kernel)
        d.report(D::err_kernel_declaration, used["launch_bounds"],
                 {"function", "launch_bounds needs callconv(gpu_kernel)"});
    return out;
}
} // namespace huc::front

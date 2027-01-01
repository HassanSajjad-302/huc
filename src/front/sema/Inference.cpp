#include "front/sema/Checker.h"

namespace huc::front {
// Only requested while checking a prepared HUC1 declaration. Bind an auto
// leaf to the initializer's existing type and let ordinary transfer checking
// decide whether permissions can be dropped at the outer level.
TypeId Checker::infer(syntax::TypeId id, TypeId actual) {
    if (d.stopped())
        return error_type;
    auto &pattern = tree.types[id];
    auto &source = types[actual];
    auto &out = p.type_refs.at(id.index);
    if (!pattern.inferred)
        return type(id);
    auto mismatch = [&] {
        d.report(D::err_auto_match, pattern.span, {text(pattern.span), source.name});
        return error_type;
    };
    switch (pattern.kind) {
    case syntax::Type::Named:
        if (actual == null_type || actual == error_type)
            return mismatch();
        return out = actual;
    case syntax::Type::Pointer: {
        if (!source.pointer())
            return mismatch();
        auto t = infer(pattern.element, source.element);
        if (t != source.element || (pattern.writable && !source.writable))
            return mismatch();
        return out = types.pointer(t, pattern.writable);
    }
    case syntax::Type::Array: {
        if (source.kind != Kind::Array)
            return mismatch();
        auto elem = infer(pattern.element, source.element);
        if (elem != source.element)
            return mismatch();
        if (pattern.count.text != "auto") {
            auto n = syntax::parse_number(pattern.count.text);
            auto count = Integer(n.digits, n.base);
            if (!count.fits(63, false) || count.low_bits() != source.count)
                return mismatch();
        }
        return out = actual;
    }
    case syntax::Type::Function: {
        if (!source.callable() || source.signature.variadic ||
            pattern.params.size() != source.signature.parameters.size() ||
            attributes(pattern.attributes, On::FunctionType).calling != source.signature.calling)
            return mismatch();
        for (size_t i = 0; i < pattern.params.size(); ++i)
            if (infer(pattern.params[i], source.signature.parameters[i]) !=
                source.signature.parameters[i])
                return mismatch();
        if (infer(pattern.element, source.signature.result) != source.signature.result)
            return mismatch();
        return out = actual;
    }
    case syntax::Type::Error:
        return mismatch();
    }
    return error_type;
}
} // namespace huc::front

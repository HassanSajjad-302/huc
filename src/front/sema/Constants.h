#pragma once

#include "huc/common/Numbers.h"
#include "huc/front/Program.h"
#include <llvm/ADT/Twine.h>

namespace huc::front::constant {
// Undefined operations can have constant form. Delay the choice of error
// or warning until we know whether another step requires startup.
enum class Form { Known, Undefined, Runtime };

struct Bounds {
    uint64_t begin;              // Byte offsets relative to the symbol.
    std::optional<uint64_t> end; // One past the last byte, if C gave a length.

    bool contains(uint64_t offset, uint64_t size = 0) const {
        return offset >= begin && (!end || (offset <= *end && size <= *end - offset));
    }
    bool contains(const Bounds &part) const {
        return part.begin >= begin && (!end || (part.end && *part.end <= *end));
    }
    bool operator==(const Bounds &) const = default;
};
// A subobject starts at one address. Its pointer can range over an
// entire array, but its flexible member ends within the element.
struct Object {
    TypeId type, array_element;
    uint64_t start = 0;
    std::optional<Bounds> bounds;

    bool operator==(const Object &) const = default;
    Bounds extent(const Types &) const;
    Object member(const Program &, SymbolId field = {}) const;
};
struct Value {
    Form form;
    InitialData data;
    std::optional<Bounds> bounds;
    TypeId array_element;
    bool known_storage = false; // A declaration or temporary, even after a runtime index.
    // Only while evaluating an aggregate pointer cast. A byte buffer
    // can have both an enclosing object and a typed payload.
    std::vector<Object> views;
    Object object(TypeId type) const { return {type, array_element, data.bits, bounds}; }
    void add_bytes(const Types &, uint64_t delta);
    void select(const Object &part) {
        data.bits = part.start;
        bounds = part.bounds;
        array_element = part.array_element;
    }
    bool known() const { return form == Form::Known; }
    // Warnings can also use offsets relative to a local object's start.
    bool located() const { return known() || bounds.has_value(); }
    static Value scalar(TypeId type, uint64_t bits) {
        return {Form::Known, {InitialData::Scalar, type, bits}};
    }
};

// An operation that its known operands make undefined. The code and its
// arguments give the error of required evaluation, the reason a warning.
struct Issue {
    ExprId operation;
    D code;
    Span site;
    std::vector<std::string> arguments;
    std::string reason;
    SymbolId declaration;
    bool required = false;
};

class Evaluator {
    const Program &p;
    const Types &types;
    const syntax::Tree &tree;
    Diagnostics &d;
    const Sources &sources;
    std::stop_token cancel;
    std::vector<Issue> issues;
    Span first_runtime;
    std::string reason;
    std::set<SymbolId> evaluating;
    bool checking_operations = false;
    bool collecting_views = false;

  public:
    Evaluator(const Program &program, Diagnostics &diags, const Sources &src,
              std::stop_token token = {})
        : p(program), types(p.types), tree(p.tree), d(diags), sources(src), cancel(token) {}
    // Classify a global of the program, report its errors and store its data.
    void global(Program &, SymbolId, bool entry_pending = false);
    // The value of any checked expression. It reports nothing.
    Value value(ExprId);
    // The same as a condition: a `bool` that is known before the link.
    Value truth(ExprId);
    // The outcome if control reaches the end of a condition. An operand
    // can decide it even when the full expression has run-time effects.
    Value outcome(ExprId);
    // The undefined operations of an expression. A runtime condition does
    // not hide its arms. Whether an operation runs is up to the caller.
    std::vector<Issue> undefined(ExprId);
    // Does this cast leave the bounds of an inline byte array for its owner?
    bool recovers_object(ExprId array, const Integer &offset, TypeId target);

  private:
    TypeId type(ExprId e) const { return p.expr(e).result_type(); }
    Span where(ExprId e) const { return tree.exprs[e].span; }
    NumberFormat format(TypeId t) const;
    TargetNumber number(const Value &value) const;
    Value runtime(Span, const llvm::Twine &);
    Value invalid(ExprId, std::string);
    void check_self(ExprId, SymbolId, bool read_pointee = false);
    Value compute(ExprId);
    Value convert(ExprId, Value, TypeId);
    std::optional<Bounds> storage(SymbolId) const;
    Object project(Value &, TypeId type) const;
    void cast_pointer(Value &, TypeId from, TypeId to) const;
    Value choice(ExprId);
    Value binary(ExprId);
    std::string spelling(ExprId, const Value &) const;
    void check_right(ExprId, const Value &);
    Value bits(ExprId, Value);
    Value record(TypeId, SymbolId, ExprId);
    Value default_value(TypeId, Span);
    bool misaligned(const Value &, unsigned align) const;
    bool can_be_absent(const InitialData &v) const {
        return v.kind == InitialData::Symbol && p.symbols[v.symbol].weak;
    }
    bool may_meet(const InitialData &, const InitialData &) const;
    Value address(ExprId, bool end_allowed);
    Value access(ExprId, Value pointer);
    Value advance(ExprId, Value, const Value &, uint64_t stride, bool subtract, bool end_allowed);
    Value address_operation(ExprId, const Value &, const Value &);
};
} // namespace huc::front::constant

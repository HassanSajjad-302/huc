#pragma once

#include "huc/common/Numbers.h"
#include "huc/front/Program.h"

namespace huc::front::constant {
// Undefined operations can have constant form. Delay the choice of error
// or warning until we know whether another step requires startup.
enum class Form { Known, Undefined, Runtime };

struct Bounds {
    uint64_t begin, end; // Relative to the symbol, including the one-past address.
};
struct Value {
    Form form;
    InitialData data;
    std::optional<Bounds> bounds;
    bool known() const { return form == Form::Known; }
    static Value scalar(TypeId type, uint64_t bits) {
        return {Form::Known, {InitialData::Scalar, type, bits}};
    }
};

class Evaluator {
    Program &p;
    const Types &types;
    const syntax::Tree &tree;
    Diagnostics &d;
    const Sources &sources;
    std::stop_token cancel;
    struct Issue {
        D code;
        Span site;
        std::vector<std::string> arguments;
        std::string reason;
        SymbolId declaration;
        bool required = false;
    };
    std::vector<Issue> issues;
    Span first_runtime;
    std::string reason;
    std::set<SymbolId> evaluating;
    std::map<ExprId, ExprId> self_addresses;
    std::set<std::pair<D, Span>> reported;

  public:
    Evaluator(Program &program, Diagnostics &diags, const Sources &src, std::stop_token token)
        : p(program), types(p.types), tree(p.tree), d(diags), sources(src), cancel(token) {}
    void global(SymbolId);

  private:
    TypeId type(ExprId e) const { return p.expr(e).result_type(); }
    Span where(ExprId e) const { return tree.exprs[e].span; }
    NumberFormat format(TypeId t) const;
    TargetNumber number(const Value &value) const;
    Value runtime(Span, std::string);
    Value invalid(ExprId, std::string);
    void diagnose(const Issue &, bool required);
    void check_self(ExprId, SymbolId, ExprId address = {});
    Value value(ExprId);
    Value compute(ExprId);
    Value convert(ExprId, Value, TypeId);
    Value choice(ExprId);
    Value binary(ExprId);
    Value bits(ExprId, Value);
    Value record(TypeId, SymbolId, ExprId);
    Value default_value(TypeId, Span);
    bool misaligned(const Value &, unsigned align) const;
    Value address(ExprId, bool end_allowed);
    Value advance(ExprId, Value, const Value &, uint64_t stride, bool subtract, bool end_allowed);
    Value address_operation(ExprId, Value, Value);
};
} // namespace huc::front::constant

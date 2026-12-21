#include "front/sema/Constants.h"
#include "front/sema/Checker.h"
#include <algorithm>

namespace huc::front {
void Checker::check_global_initializers() {
    constant::Evaluator evaluator(p, d, sources, req.cancellation);
    for (auto id : p.globals)
        evaluator.global(id);
}

namespace constant {
NumberFormat Evaluator::format(TypeId id) const {
    auto &t = types[id];
    return {static_cast<unsigned>(t.size * 8), t.is_signed, t.kind == Kind::Float};
}
TargetNumber Evaluator::number(const Value &v) const {
    return {v.data.bits, format(v.data.type)};
}
Value Evaluator::runtime(Span site, std::string step) {
    if (!first_runtime) {
        first_runtime = site;
        reason = std::move(step);
    }
    return {Form::Runtime};
}
Value Evaluator::invalid(ExprId id, std::string why) {
    auto &op = tree.exprs[id].op;
    issues.push_back({D::err_constant_operation, op.span, {why, op.text}, why});
    return {Form::Undefined};
}

void Evaluator::diagnose(const Issue &issue, bool required) {
    auto code = required || issue.required            ? issue.code
                : issue.code == D::err_constant_index ? D::warn_array_bounds
                                                      : D::warn_startup_undefined;
    if (!reported.emplace(code, issue.site).second)
        return;
    if (code == D::warn_startup_undefined) {
        d.report(code, issue.site, {issue.reason});
    } else if (code == D::warn_array_bounds) {
        d.report(code, issue.site, {issue.arguments[0], issue.arguments[1], issue.reason});
    } else {
        auto &diagnostic = d.report(code, issue.site, issue.arguments);
        if (issue.declaration) {
            auto &s = p.symbols[issue.declaration];
            diagnostic.note(D::note_declaration, s.span, {s.name});
        }
    }
}

// The declaration is visible for address formation only. This is a name
// rule, so also check the operands a constant choice will later skip.
void Evaluator::check_self(ExprId id, SymbolId global, bool read_pointee) {
    auto &h = p.expr(id);
    if (h.op == Op::Variable && h.symbol == global) {
        auto &s = p.symbols[global];
        d.report(D::err_global_self_read, where(id), {s.name})
            .explain("only the address is available here")
            .note(D::note_declaration, s.span, {s.name});
    }
    auto &args = tree.exprs[id].args;
    // A load through &place reads place itself. Forming &place alone
    // needs only its address inputs, including any index expressions.
    if (h.op == Op::Address && !read_pointee) {
        p.each_address_input(args[0], [&](ExprId input) { check_self(input, global); });
        return;
    }
    for (size_t i = 0; i < args.size(); ++i) {
        // Follow only the pointer supplying the load. The condition,
        // offsets and arguments of calls are independent expressions.
        bool load = false;
        switch (h.op) {
        case Op::Deref:
            load = true;
            break;
        case Op::Field:
        case Op::Index:
            load = h.arrow && i == 0;
            break;
        case Op::VolatileLoad:
            load = i == 1;
            break;
        case Op::Old:
            load = read_pointee;
            break;
        case Op::Cast:
            // Pointer casts and a direct round trip through usize retain
            // the address. Do not infer aliases from numeric conversions.
            load = read_pointee && (types[h.type].pointer() || types[type(args[i])].pointer());
            break;
        case Op::Conditional:
            load = read_pointee && i != 0;
            break;
        case Op::Binary:
            load = read_pointee && types[h.type].pointer() && types[type(args[i])].pointer();
            break;
        default:
            break;
        }
        check_self(args[i], global, load);
    }
}

void Evaluator::global(SymbolId id) {
    poll(cancel);
    auto &g = p.symbols[id];
    auto expr = p.definition(id).value;
    auto before = d.error_count();
    if (expr)
        check_self(expr, id);
    if (before != d.error_count())
        return;
    first_runtime = {};
    issues.clear();
    Value result = g.attrs.noinit ? Value{Form::Known, {InitialData::Unwritten, g.type}}
                   : expr         ? value(expr)
                                  : default_value(g.type, g.span);
    bool invalid = result.form == Form::Undefined || d.error_count() != before;
    for (auto &issue : issues) {
        diagnose(issue, result.form != Form::Runtime);
        invalid |= issue.required;
    }
    // Promoting a startup warning must not change the classification or
    // suppress the independent missing-entry diagnostic.
    if (invalid)
        return;
    g.constant = result.known();
    if (g.constant)
        p.initializers.emplace(id, std::move(result.data));
    if (!p.entry && (!g.constant || types[g.type].advanced)) {
        auto &message = d.report(D::err_global_startup, first_runtime ? first_runtime : g.span,
                                 {g.name, g.constant ? "shutdown" : "startup"});
        if (first_runtime)
            message.explain(reason).note(D::note_declaration, g.span, {g.name});
    }
}

Value Evaluator::default_value(TypeId id, Span site) {
    auto &t = types[id];
    if (t.native_union())
        return {Form::Known, {InitialData::Unwritten, id}};
    if (t.kind == Kind::Record && !t.foreign)
        return record(id, p.default_init(id), {});
    if (t.kind == Kind::Array) {
        auto elem = default_value(t.element, site);
        if (!elem.known())
            return elem;
        Value v{Form::Known, {InitialData::Repeat, id}};
        v.data.parts.push_back(std::move(elem.data));
        return v;
    }
    return {Form::Known, {InitialData::Zero, id}};
}

Value Evaluator::record(TypeId type, SymbolId init, ExprId id) {
    auto &fn = p.symbols[init];
    auto &t = types[type];
    auto site = id ? where(id) : fn.span;
    auto *args = id ? &tree.exprs[id].args : nullptr;
    if (!fn.attrs.fieldwise || t.advanced) {
        if (args)
            for (size_t j = 1; j < args->size(); ++j)
                value((*args)[j]);
        return runtime(site, "construction of '" + t.name + "' requires startup");
    }
    Value out{Form::Known, {InitialData::Record, type, 0, init}};
    size_t arg = 1;
    for (auto &field : fn.initializers) {
        auto member = field.field ? p.symbols[field.field].type : t.base;
        auto input = field.parameter ? args->at(arg++) : field.value;
        // A default initializer can construct a value of its own type
        // indirectly. Never recursively expand the same omitted step.
        if (!field.parameter && !evaluating.insert(init).second)
            return runtime(site, "recursive default initialization");
        auto v = input ? convert(input, value(input), member) : default_value(member, site);
        if (!field.parameter)
            evaluating.erase(init);
        if (v.known() && v.data.symbolic() && field.field) {
            auto &slot = p.symbols[field.field];
            if (slot.attrs.bits &&
                (*slot.attrs.bits != 8 * types[usize_type].size || slot.bit_offset % 8 != 0))
                v = runtime(site, "a partial bit-field needs the final address bits");
        }
        out.form = std::max(out.form, v.form);
        out.data.parts.push_back(std::move(v.data));
    }
    return out;
}

Value Evaluator::choice(ExprId id) {
    auto &e = tree.exprs[id];
    auto first = issues.size();
    auto condition = value(e.args[0]);
    // A reached constant condition is required independently of the
    // surrounding aggregate. A runtime condition selects no known path.
    if (condition.form != Form::Runtime)
        for (size_t i = first; i < issues.size(); ++i)
            issues[i].required = true;
    if (!condition.known())
        return condition;
    bool take = condition.data.symbolic() || condition.data.bits;
    p.constant_choices[id] = take;
    if (p.expr(id).op == Op::Conditional)
        return value(e.args[take ? 1 : 2]);
    if (take == (e.op.text == "||"))
        return Value::scalar(bool_type, take);
    auto right = value(e.args[1]);
    if (!right.known())
        return right;
    return Value::scalar(bool_type, right.data.symbolic() || right.data.bits);
}

Value Evaluator::convert(ExprId id, Value v, TypeId dest) {
    if (!v.known() || v.data.type == dest)
        return v;
    auto from = v.data.type;
    auto &s = types[from], &t = types[dest];
    if (v.data.symbolic()) {
        // A same-width integer cast preserves the full relocation.
        // Narrowing it would need bits that only the linker knows.
        bool data_address =
            !s.callable() && !t.callable() &&
            (t.pointer() || (t.kind == Kind::Integer && t.size == types[usize_type].size));
        if (!data_address && !(s.callable() && t.callable()))
            return runtime(where(id), "the conversion needs the final address");
    } else if (t.callable() && !s.callable() && from != null_type) {
        return runtime(where(id), "the function address is obtained from an integer");
    } else if (s.numeric() && t.numeric()) {
        auto n = number(v);
        auto bits = n.convert(format(dest));
        if (!bits) {
            issues.push_back({D::err_constant_conversion,
                              tree.exprs[id].op.span,
                              {n.str(), t.name},
                              "conversion of " + n.str() + " to '" + t.name + "'"});
            return {Form::Undefined};
        }
        v.data.bits = *bits;
    } else if (t.kind == Kind::Enum && !t.enumerators.contains(v.data.bits & t.mask())) {
        auto n = number(v).str();
        issues.push_back({D::err_enum_member,
                          tree.exprs[id].op.span,
                          {n, t.name},
                          "conversion of " + n + " to '" + t.name + "'",
                          t.declaration});
        return {Form::Undefined};
    }
    v.data.type = dest;
    return v;
}

// Only packed sequences of numeric scalars enter this operation. Write
// each element in x86-64 target order, independently of host byte order.
Value Evaluator::bits(ExprId id, Value input) {
    if (!input.known())
        return input;
    auto dest = p.expr(id).type;
    auto &t = types[dest];
    if (input.data.kind == InitialData::Scalar && t.kind != Kind::Array)
        return Value::scalar(dest, input.data.bits);
    std::string bytes;
    bytes.reserve(t.size);
    auto append = [&](auto &&append, const InitialData &v) -> bool {
        switch (v.kind) {
        case InitialData::Scalar:
            for (unsigned i = 0; i < types[v.type].size; ++i)
                bytes += static_cast<char>(v.bits >> (8 * i));
            return true;
        case InitialData::Bytes:
            bytes += v.bytes;
            return true;
        case InitialData::Array:
            for (auto &part : v.parts)
                if (!append(append, part))
                    return false;
            return true;
        default:
            return false;
        }
    };
    if (!append(append, input.data))
        return runtime(where(id), "bit_as needs the final address bits");
    if (t.kind == Kind::Array)
        return {Form::Known, {InitialData::Bytes, dest, 0, {}, std::move(bytes)}};
    uint64_t result = 0;
    for (size_t i = 0; i < bytes.size(); ++i)
        result |= uint64_t(static_cast<unsigned char>(bytes[i])) << (i * 8);
    return Value::scalar(dest, result);
}

Value Evaluator::binary(ExprId id) {
    auto &e = tree.exprs[id];
    auto &op = e.op.text;
    if (op == "&&" || op == "||")
        return choice(id);
    auto left = value(e.args[0]);
    auto right = value(e.args[1]);
    if (!left.known() || !right.known())
        return {std::max(left.form, right.form)};
    if (left.data.symbolic() || right.data.symbolic() || types[left.data.type].pointer() ||
        types[right.data.type].pointer())
        return address_operation(id, std::move(left), std::move(right));
    auto computed = number(left).binary(op, number(right));
    if (!computed.error.empty())
        return invalid(id, std::string(computed.error) + " in " + number(left).str() +
                               types[left.data.type].name + " " + op + " " + number(right).str() +
                               types[right.data.type].name);
    return Value::scalar(p.expr(id).type, computed.bits);
}

Value Evaluator::value(ExprId id) {
    poll(cancel);
    auto result = compute(id);
    if (p.expr(id).convert_to)
        return convert(id, std::move(result), type(id));
    return result;
}

Value Evaluator::compute(ExprId id) {
    auto &h = p.expr(id);
    auto &e = tree.exprs[id];
    auto &t = types[h.type];
    switch (h.op) {
    case Op::Value:
    case Op::Layout:
        return Value::scalar(h.type, h.bits & t.mask());
    case Op::Function:
        if (h.member_call) {
            value(e.args.front());
            return runtime(e.span, "method call");
        }
        if (t.slot())
            return Value::scalar(h.type, h.bits);
        return {Form::Known, {InitialData::Symbol, h.type, 0, h.symbol}};
    case Op::String:
        return {Form::Known,
                {InitialData::String, h.type, 0, {}, h.bytes},
                Bounds{0, h.bytes.size() + 1}};
    case Op::Address: {
        auto result = address(e.args.front(), true);
        result.data.type = h.type;
        return result;
    }
    case Op::Old:
        return value(e.args.front());
    case Op::Cast:
        return convert(id, value(e.args.front()), h.type);
    case Op::BitCast:
        return bits(id, value(e.args.front()));
    case Op::Construct:
        return record(h.type, h.symbol, id);
    case Op::Array: {
        Value result{Form::Known, {InitialData::Array, h.type}};
        for (auto arg : e.args) {
            auto v = value(arg);
            result.form = std::max(result.form, v.form);
            result.data.parts.push_back(std::move(v.data));
        }
        return result;
    }
    case Op::Unary: {
        auto v = value(e.args[0]);
        if (!v.known())
            return v;
        if (e.op.text == "!")
            return Value::scalar(bool_type, !v.data.symbolic() && !v.data.bits);
        if (v.data.symbolic() && e.op.text != "+")
            return runtime(e.op.span, "the operator needs the final address bits");
        if (v.data.symbolic())
            return v;
        auto result = number(v).unary(e.op.text);
        if (!result.error.empty())
            return invalid(id, std::string(result.error) + " negating " + number(v).str());
        return Value::scalar(h.type, result.bits);
    }
    case Op::Conditional:
        return choice(id);
    case Op::Binary:
        return binary(id);
    case Op::Variable:
        return runtime(e.span, "read of '" + p.symbols[h.symbol].name + "'");
    case Op::Index:
    case Op::Field:
    case Op::Deref:
        address(id, false);
        return runtime(e.span, "read of stored data");
    default:
        // Inspect every reached argument even though an ordinary call
        // or an effect already requires startup.
        for (auto arg : e.args)
            if (p.expr(arg).checked)
                value(arg);
        if (h.op == Op::Call && h.symbol)
            return runtime(e.span, "call to '" + p.symbols[h.symbol].name + "'");
        return runtime(e.span, "runtime operation '" + e.op.text + "'");
    }
}
} // namespace constant
} // namespace huc::front

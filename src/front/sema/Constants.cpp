#include "front/sema/Constants.h"
#include "front/sema/Checker.h"
#include <algorithm>
#include <llvm/Support/SaveAndRestore.h>

namespace huc::front {
void Checker::check_global_initializers() {
    constant::Evaluator evaluator(p, d, sources, req.cancellation);
    for (auto id : p.globals) {
        evaluator.global(p, id);
        if (d.stopped())
            return;
    }
}

namespace constant {
NumberFormat Evaluator::format(TypeId id) const {
    auto &t = types[id];
    return {static_cast<unsigned>(t.size * 8), t.is_signed, t.kind == Kind::Float};
}
TargetNumber Evaluator::number(const Value &v) const {
    return {v.data.bits, format(v.data.type)};
}
Value Evaluator::runtime(Span site, const llvm::Twine &step) {
    if (!first_runtime) {
        first_runtime = site;
        reason = step.str();
    }
    return {Form::Runtime};
}
Value Evaluator::invalid(ExprId id, std::string why) {
    auto &e = tree.exprs[id];
    auto &op = e.kind == syntax::Expr::Call ? tree.exprs[e.args.front()].op : e.op;
    issues.push_back({id, D::err_constant_operation, op.span, {why, op.text}, why});
    return {Form::Undefined};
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

void Evaluator::global(Program &program, SymbolId id, bool entry_pending) {
    poll(cancel);
    auto &g = program.symbols[id];
    auto expr = p.definition(id).value;
    if (expr)
        check_self(expr, id);
    if (d.stopped())
        return;
    first_runtime = {};
    issues.clear();
    Value result = g.attrs.noinit ? Value{Form::Known, {InitialData::Unwritten, g.type}}
                   : expr         ? value(expr)
                                  : default_value(g.type, g.span);
    // A runtime initializer can still have a required condition. The
    // warnings cover its other undefined operations.
    for (auto &issue : issues) {
        if (result.form == Form::Runtime && !issue.required)
            continue;
        auto &message = d.report(issue.code, issue.site, issue.arguments);
        if (issue.declaration) {
            auto &s = p.symbols[issue.declaration];
            message.note(D::note_declaration, s.span, {s.name});
        }
        return;
    }
    g.constant = result.known();
    if (g.constant)
        program.initializers.emplace(id, std::move(result.data));
    if (!entry_pending && !p.entry && (!g.constant || types[g.type].advanced)) {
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
    // The warning pass visits each field default separately. At a call
    // it needs only the supplied arguments, even for a fieldwise init.
    if (checking_operations || !fn.attrs.fieldwise || t.advanced) {
        if (args)
            for (size_t j = 1; j < args->size(); ++j)
                value((*args)[j]);
        return runtime(site, llvm::Twine("construction of '") + t.name + "' requires startup");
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
    auto condition = truth(e.args[0]);
    // A reached constant condition is required independently of the
    // surrounding aggregate. A runtime condition selects no known path.
    if (condition.form != Form::Runtime)
        for (size_t i = first; i < issues.size(); ++i)
            issues[i].required = true;
    if (!condition.known()) {
        if (checking_operations)
            for (size_t i = 1; i < e.args.size(); ++i)
                value(e.args[i]);
        return condition;
    }
    bool take = condition.data.bits;
    if (p.expr(id).op == Op::Conditional)
        return value(e.args[take ? 1 : 2]);
    return take == (e.op.text == "||") ? condition : truth(e.args[1]);
}

Value Evaluator::truth(ExprId id) {
    auto v = value(id);
    if (!v.known())
        return {v.form};
    if (can_be_absent(v.data))
        return runtime(where(id), "a weak C symbol can be absent");
    if (v.data.symbolic() && may_meet(v.data, {}))
        return runtime(where(id), "the test needs the final address bits");
    return Value::scalar(bool_type, v.data.symbolic() || v.data.bits);
}

Value Evaluator::outcome(ExprId id) {
    // A comparison can have a known outcome even when evaluating its
    // operands requires startup. Leave that distinction intact in value().
    auto &h = p.expr(id);
    if (h.op == Op::Binary && h.constant)
        return Value::scalar(bool_type, h.bits);
    auto result = truth(id);
    if (result.known())
        return result;
    auto &e = tree.exprs[id];
    if (h.op == Op::Unary && e.op.text == "!") {
        if (auto input = outcome(e.args.front()); input.known())
            return Value::scalar(bool_type, !input.data.bits);
    }
    if (!e.short_circuit_binary())
        return result;
    auto left = outcome(e.args[0]);
    bool decisive = e.op.text == "||";
    if (left.known() && bool(left.data.bits) == decisive)
        return left;
    auto right = outcome(e.args[1]);
    if (type(e.args[1]) == never_type || (right.known() && bool(right.data.bits) == decisive))
        return Value::scalar(bool_type, decisive);
    return left.known() ? right : result;
}

std::vector<Issue> Evaluator::undefined(ExprId id) {
    issues.clear();
    checking_operations = true;
    value(id);
    checking_operations = false;
    return std::exchange(issues, {});
}

Value Evaluator::convert(ExprId id, Value v, TypeId dest) {
    if (v.data.type == dest)
        return v;
    auto from = v.data.type;
    auto &s = types[from], &t = types[dest];
    if ((t.pointer() || dest == usize_type) &&
        (v.known() || (checking_operations && v.form == Form::Runtime)))
        cast_pointer(v, s.element, t.element);
    if (!v.known()) {
        // A pointer cast or an unchanged round trip through usize keeps
        // the storage. Its numeric address is still unknown.
        if ((!s.pointer() && from != usize_type) || (!t.pointer() && dest != usize_type))
            return {v.form};
        v.data.type = dest;
        return v;
    }
    // In a constant initializer, check the pointer when it is formed.
    // A bare usize still wraps. Runtime casts generate no bounds check.
    if (!checking_operations && from == usize_type && t.pointer() && v.bounds &&
        (!v.bounds->contains(v.data.bits) || (v.data.symbolic() && v.data.bits > INT64_MAX)))
        return invalid(id, "address outside the object");
    if (v.data.symbolic()) {
        // A same-width integer cast preserves the full relocation.
        // Narrowing it would need bits that only the linker knows.
        // A function type takes back only an unchanged function address.
        bool preserved = t.callable()
                             ? v.data.kind == InitialData::Symbol && !v.data.bits &&
                                   p.symbols[v.data.symbol].kind == SymbolKind::Function
                             : (t.pointer() && !s.callable()) ||
                                   (t.kind == Kind::Integer && t.size == types[usize_type].size);
        if (!preserved)
            return runtime(where(id), "the conversion needs the final address");
    } else if (t.callable() && !s.callable() && from != null_type) {
        return runtime(where(id), "the function address is obtained from an integer");
    } else if (s.numeric() && t.numeric()) {
        auto n = number(v);
        auto bits = n.convert(format(dest));
        if (!bits) {
            issues.push_back({id,
                              D::err_constant_conversion,
                              tree.exprs[id].op.span,
                              {n.str(), t.name},
                              "conversion of " + n.str() + " to '" + t.name + "'"});
            return {Form::Undefined};
        }
        v.data.bits = *bits;
    } else if (t.kind == Kind::Enum && !t.enumerators.contains(v.data.bits & t.mask())) {
        auto n = number(v).str();
        issues.push_back({id,
                          D::err_enum_member,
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
        return {input.form};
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

std::string Evaluator::spelling(ExprId id, const Value &v) const {
    return v.known() ? number(v).str() + types[v.data.type].name
                     : std::string(sources.text(where(id)));
}
// A zero divisor or an invalid shift count is undefined for every left operand.
void Evaluator::check_right(ExprId id, const Value &right) {
    auto &e = tree.exprs[id];
    std::string_view op = e.op.text;
    if (op.ends_with('='))
        op.remove_suffix(1);
    if (!right.known() || right.data.symbolic() ||
        (op != "/" && op != "%" && op != "<<" && op != ">>"))
        return;
    auto left = type(e.args[0]);
    if (types[left].kind != Kind::Integer)
        return;
    TargetNumber zero{0, format(left)};
    if (auto error = zero.binary(op, number(right)).error; !error.empty())
        invalid(id, std::string(error) + " in " + spelling(e.args[0], {Form::Runtime}) + " " +
                        e.op.text + " " + spelling(e.args[1], right));
}

Value Evaluator::binary(ExprId id) {
    auto &e = tree.exprs[id];
    auto &op = e.op.text;
    if (e.short_circuit_binary())
        return choice(id);
    auto left = value(e.args[0]);
    auto right = value(e.args[1]);
    auto &result = types[p.expr(id).type];
    if (result.pointer()) {
        if (types[type(e.args[1])].pointer())
            std::swap(left, right);
        return advance(id, std::move(left), right, types[result.element].size, op == "-", true);
    }
    // An unsigned byte offset preserves a relocation or a known
    // position within a local object. The arithmetic itself wraps.
    if (p.expr(id).type == usize_type && (op == "+" || op == "-")) {
        auto can_offset = [](const Value &base, const Value &amount) {
            // A numeric address is still a known integer addend, even
            // when a cast retained its type for a later projection.
            return amount.known() && !amount.data.symbolic() &&
                   (base.data.symbolic() || (!base.known() && !base.views.empty()) ||
                    (base.bounds && !amount.bounds));
        };
        if (op == "+" && can_offset(right, left))
            std::swap(left, right);
        if (can_offset(left, right)) {
            left.add_bytes(types, op == "+" ? right.data.bits : -right.data.bits);
            return left;
        }
    }
    // A relocation hides the left operand's bits just as a runtime read does.
    if (!left.known() || left.data.symbolic())
        check_right(id, right);
    if (!left.known() || !right.known()) {
        // Two named local places have comparable offsets even though
        // neither address is a constant initializer.
        if (checking_operations && op == "-" && types[type(e.args[0])].pointer() &&
            left.data.kind == InitialData::Symbol && right.data.kind == InitialData::Symbol)
            address_operation(id, left, right);
        return {std::max(left.form, right.form)};
    }
    if (p.expr(id).constant)
        return Value::scalar(bool_type, p.expr(id).bits);
    if (left.data.symbolic() || right.data.symbolic() || types[left.data.type].pointer() ||
        types[right.data.type].pointer())
        return address_operation(id, left, right);
    auto computed = number(left).binary(op, number(right));
    if (!computed.error.empty())
        return invalid(id, std::string(computed.error) + " in " + spelling(e.args[0], left) + " " +
                               op + " " + spelling(e.args[1], right));
    return Value::scalar(p.expr(id).type, computed.bits);
}

Value Evaluator::value(ExprId id) {
    poll(cancel);
    auto result = compute(id);
    if (checking_operations && result.form == Form::Runtime && types[p.expr(id).type].pointer())
        result.data.type = p.expr(id).type;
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
            auto receiver = value(e.args.front());
            if (h.arrow)
                access(id, std::move(receiver));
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
    case Op::Cast: {
        llvm::SaveAndRestore guard(collecting_views);
        collecting_views |=
            t.pointer() && (types[t.element].aggregate() || type(e.args.front()) == usize_type);
        return convert(id, value(e.args.front()), h.type);
    }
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
        const bool negate = e.op.text == "!";
        auto v = negate ? truth(e.args[0]) : value(e.args[0]);
        if (!v.known()) {
            if (e.op.text == "+")
                return v;
            return {v.form};
        }
        if (negate)
            return Value::scalar(bool_type, !v.data.bits);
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
        return runtime(e.span, llvm::Twine("read of '") + p.symbols[h.symbol].name + "'");
    case Op::Index:
    case Op::Field:
    case Op::Deref:
        address(id, false);
        return runtime(e.span, "read of stored data");
    case Op::InitAt:
    case Op::DropAt:
    case Op::VolatileLoad:
    case Op::VolatileStore: {
        auto pointer = value(e.args[1]);
        if (e.args.size() == 3)
            value(e.args[2]);
        if (h.op != Op::DropAt || types[types[type(e.args[1])].element].advanced)
            access(id, std::move(pointer));
        return runtime(e.span, llvm::Twine("call to '") + tree.exprs[e.args[0]].op.text + "'");
    }
    default:
        // Inspect every reached argument even though an ordinary call
        // or an effect already requires startup.
        for (auto arg : e.args)
            if (p.expr(arg).checked) {
                auto v = value(arg);
                if (h.op == Op::Assign && arg == e.args[1])
                    check_right(id, v);
            }
        if (h.op == Op::Call && h.symbol)
            return runtime(e.span, llvm::Twine("call to '") + p.symbols[h.symbol].name + "'");
        return runtime(e.span, llvm::Twine("runtime operation '") + e.op.text + "'");
    }
}
} // namespace constant
} // namespace huc::front

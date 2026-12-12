#include "front/sema/Checker.h"
#include <algorithm>

namespace huc::front {
using syntax::Expr;

SymbolId Checker::resolve_init(TypeId type, ExprId id) {
    auto &e = tree.exprs[id];
    auto &record = types[type];
    struct Candidate {
        SymbolId id;
        std::vector<int> scores;
    };
    std::vector<Candidate> viable;
    struct Rejected {
        SymbolId id;
        size_t argument;
    };
    std::vector<Rejected> rejected;
    auto &inits = record.constructors;
    if (inits.size() == 1 &&
        types[symbols[inits.front()].type].signature.parameters.size() == e.args.size())
        return inits.front();
    for (auto init : inits) {
        auto &sig = types[symbols[init].type].signature;
        if (sig.parameters.size() != e.args.size()) {
            rejected.push_back({init, 0});
            continue;
        }
        Candidate candidate{init};
        for (size_t j = 1; j < e.args.size(); ++j) {
            int score = argument_rank(e.args[j], sig.parameters[j]);
            if (score < 0) {
                rejected.push_back({init, j});
                break;
            }
            candidate.scores.push_back(score);
        }
        if (candidate.scores.size() + 1 == e.args.size())
            viable.push_back(std::move(candidate));
    }
    if (viable.empty()) {
        if (inits.empty())
            d.report(D::err_missing_init, e.span, {record.name, "construction"});
        else {
            auto &msg = d.report(D::err_no_match, e.span, {"initializer", text(id)});
            for (auto [init, argument] : rejected) {
                auto &function = symbols[init];
                auto &type = types[function.type];
                auto &params = type.signature.parameters;
                auto pos = function.span;
                std::string reason;
                if (!argument) {
                    auto count = params.empty() ? 0 : params.size() - 1;
                    reason = "expects " + std::to_string(count) +
                             (count == 1 ? " argument" : " arguments");
                } else {
                    auto &required = types[params[argument]];
                    reason = "cannot take '" + text(e.args[argument]) + "' as argument " +
                             std::to_string(argument) + " of type '" + required.name + "'";
                    if (argument < function.params.size())
                        pos = symbols[function.params[argument]].span;
                }
                msg.note(D::note_candidate, pos, {type.name, reason});
            }
        }
        return {};
    }
    auto better = [](const Candidate &a, const Candidate &b) {
        bool strict = false;
        for (size_t j = 0; j < a.scores.size(); ++j) {
            if (a.scores[j] > b.scores[j])
                return false;
            strict |= a.scores[j] < b.scores[j];
        }
        return strict;
    };
    for (auto &v : viable)
        if (std::all_of(viable.begin(), viable.end(),
                        [&](auto &other) { return other.id == v.id || better(v, other); }))
            return v.id;
    auto &msg = d.report(D::err_ambiguous_call, e.span, {text(id)});
    for (auto &v : viable) {
        if (std::any_of(viable.begin(), viable.end(),
                        [&](auto &other) { return better(other, v); }))
            continue;
        msg.note(D::note_candidate, symbols[v.id].span,
                 {types[symbols[v.id].type].name, "is viable"});
    }
    return {};
}

void Checker::check_arguments(ExprId id, TypeId fn, size_t skip) {
    auto &e = tree.exprs[id];
    auto &sig = types[fn].signature;
    auto count = e.args.size() - 1;
    if (sig.parameters.size() < skip) {
        d.report(D::err_not_callable, e.span, {text(e.args.front()), types[fn].name});
        return;
    }
    auto arity = sig.parameters.size() - skip;
    if (count < arity || (!sig.variadic && count != arity)) {
        auto &msg = d.report(D::err_call_arity, e.span,
                             {text(e.args.front()), std::to_string(arity), std::to_string(count)});
        if (auto sym = p.expr(e.args.front()).symbol; sym && symbols[sym].span)
            msg.note(D::note_declaration, symbols[sym].span, {symbols[sym].name});
        return;
    }
    auto chosen = p.expr(id).symbol;
    const bool fieldwise = chosen && symbols[chosen].attrs.fieldwise;
    for (size_t j = 0; j < count; ++j) {
        auto child = e.args[j + 1];
        if (j < arity) {
            auto param = sig.parameters[j + skip];
            if (chosen && j + skip < symbols[chosen].params.size()) {
                auto &s = symbols[symbols[chosen].params[j + skip]];
                auto type = tree.decls[s.declaration].type;
                requirements[child.index] = type ? tree.types[type].span : s.span;
            } else if (chosen)
                requirements[child.index] = symbols[chosen].span;
            if (types[param].aggregate())
                require_object(param, where(child), "argument");
            if (tree.exprs[child].kind == Expr::Old && !fieldwise) {
                // The saved value is already the bound argument.
                expression(child, param);
                convert(child, param);
            } else
                transfer(child, param);
        } else {
            auto t = expression(child);
            auto &info = types[t];
            if (info.kind == Kind::Bool || (info.kind == Kind::Integer && info.size < 4))
                p.expr(child).convert_to = i32_type;
            else if (t == builtin(Builtin::F32))
                p.expr(child).convert_to = builtin(Builtin::F64);
            else if (!info.numeric() && !info.pointer() &&
                     !(info.callable() && info.signature.calling == Convention::C))
                d.report(D::err_c_variadic, where(child), {std::to_string(j + 1), info.name});
            check_read(child);
        }
    }
}

// Bind every non-contextual part while the original scope is live.
// Only literal typing and choice among the completed init set can wait.
void Checker::prepare_argument(ExprId id) {
    auto &node = tree.exprs[id];
    if (node.kind == Expr::Array) {
        for (auto child : node.args)
            prepare_argument(child);
    } else if (node.kind == Expr::Conditional) {
        condition(node.args.front());
        prepare_argument(node.args[1]);
        prepare_argument(node.args[2]);
    } else if (node.kind == Expr::Old)
        prepare_argument(node.args.front());
    else
        hint(id);
}

TypeId Checker::call(ExprId id, TypeId) {
    auto &e = tree.exprs[id];
    auto &h = p.expr(id);
    auto head = e.args.front();
    auto &callee = tree.exprs[head];
    if (callee.kind == Expr::Symbol && callee.path.parts.size() == 1 &&
        intrinsic_name(callee.op.text))
        return storage(id, callee.op.text);
    if (callee.kind == Expr::Symbol && callee.path.parts.size() == 1 && callee.op.text == "panic" &&
        !lookup(callee.path, false)) {
        d.report(D::err_unsupported, where(head), {"a built-in panic call", "HUC0"})
            .explain("declare a function returning never with the required signature");
        return error_type;
    }
    auto t = expression(head, {}, true);
    if (t == error_type)
        return error_type;
    auto &target = p.expr(head);
    if (target.op == Op::TypeName) {
        h.op = Op::Construct;
        require_object(t, e.span, "construction", id == base_entry);
        auto resolve = [this, t, id]() {
            auto &h = p.expr(id);
            auto init = resolve_init(t, id);
            h.symbol = init;
            if (init)
                check_arguments(id, symbols[init].type, 1);
        };
        if (types[t].sealed || types[t].kind != Kind::Record || types[t].foreign)
            resolve();
        else {
            // Resolve names now even if the initializer set is still incomplete.
            for (size_t j = 1; j < e.args.size(); ++j)
                prepare_argument(e.args[j]);
            pending.push_back([this, resolve, position = boundary] {
                auto saved = boundary;
                boundary = position;
                resolve();
                boundary = saved;
            });
        }
        return t;
    }
    if (!types[t].callable()) {
        d.report(D::err_not_callable, where(head), {text(head), types[t].name});
        return error_type;
    }
    h.op = Op::Call;
    h.symbol = target.op == Op::Function ? target.symbol : SymbolId{};
    h.member_call = target.member_call;
    h.dispatch = target.dispatch || types[t].slot();
    if (h.symbol && symbols[h.symbol].foreign) {
        auto &f = c.decl(symbols[h.symbol].foreign);
        if (f.returns_twice)
            d.report(D::err_c_returns_twice, e.span, {f.name});
    }
    check_arguments(id, t, h.member_call ? 1 : 0);
    auto result = types[t].signature.result;
    if (result != never_type && result != void_type)
        require_object(result, e.span, "call result");
    return result;
}

TypeId Checker::storage(ExprId id, std::string_view op) {
    auto &e = tree.exprs[id];
    auto &h = p.expr(id);
    bool position = op.starts_with("source_") || op.starts_with("staged_");
    unsigned count = position ? 0 : op == "init_at" || op == "volatile_store" ? 2 : 1;
    if (e.args.size() != count + 1) {
        d.report(D::err_intrinsic_arguments, e.span,
                 {std::string(op), std::to_string(count), std::to_string(e.args.size() - 1)});
        return error_type;
    }
    if (position) {
        auto site = tree.exprs[e.args.front()].op.span;
        auto &file = sources[site.file];
        h.constant = true;
        if (op.ends_with("line")) {
            h.op = Op::Value;
            h.bits = file.locate(site.begin).line;
            return u32_type;
        }
        h.op = Op::String;
        h.bytes = file.logical_name;
        return types.pointer(char_type, false);
    }
    auto pointer = e.args[1];
    auto ptr = expression(pointer);
    auto &t = types[ptr];
    if (ptr == error_type)
        return error_type;
    bool load = op == "volatile_load";
    bool io = op.starts_with("volatile_");
    if (!t.pointer() || (!load && !t.writable)) {
        d.report(D::err_storage_pointer, where(pointer), {std::string(op), t.name});
        return error_type;
    }
    auto elem = t.element;
    require_object(elem, e.span, std::string(op), op == "drop_at");
    auto &data = types[elem];
    if (io && data.aggregate())
        d.report(D::err_c_volatile, e.span, {std::string(op)});
    if (count == 2)
        transfer(e.args[2], elem);
    if (op == "drop_at") {
        h.op = Op::DropAt;
    } else if (op == "init_at") {
        h.op = Op::InitAt;
    } else
        h.op = load ? Op::VolatileLoad : Op::VolatileStore;
    return load ? elem : void_type;
}
} // namespace huc::front

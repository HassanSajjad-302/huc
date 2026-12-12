#include "front/sema/Checker.h"
#include <algorithm>

namespace huc::front {
using syntax::Decl;
using syntax::Expr;
using syntax::Stmt;

void Checker::check_variable(DeclId key, bool global) {
    auto &decl = tree.decls[key];
    auto t = type(decl.type);
    auto a = attributes(decl.attributes, global ? On::Global : On::Local);
    if (a.noinit && (decl.value || (global && !decl.mut)))
        d.report(D::err_noinit, decl.name.span, {global ? "this global" : "an initialized local"});
    if (a.result) {
        auto &fn = symbols[function];
        if (auto other = result_local())
            d.report(D::err_result_overlap, decl.name.span, {decl.name.text, symbols[other].name})
                .note(D::note_declaration, symbols[other].span, {symbols[other].name});
        if (types[fn.type].signature.result != t || !types[t].object())
            d.report(D::err_result_declaration, decl.name.span,
                     {decl.name.text, "expected exactly the function's result type"})
                .note(D::note_required_type, fn.span,
                      {types[types[fn.type].signature.result].name});
    }
    require_object(t, decl.name.span, global ? "global" : "local");
    // Do not put the new name into scope while resolving its initializer.
    if (decl.value) {
        requirements[decl.value.index] = tree.types[decl.type].span;
        transfer(decl.value, t);
    } else if (!a.noinit) {
        if (!decl.mut)
            d.report(D::err_initializer_required, decl.name.span, {decl.name.text});
        else
            check_default(t, decl.name.span);
    }
    auto id = declare(key, global ? SymbolKind::Global : SymbolKind::Local, t);
    symbols[id].attrs = a;
    auto check_alignment = [this, id] {
        auto &s = symbols[id];
        auto &ty = types[s.type];
        if (s.attrs.align && s.attrs.align < ty.align)
            d.report(D::err_alignment, s.span,
                     {std::to_string(s.attrs.align), ty.name, req.target.triple});
        s.alignment = std::max(ty.align, s.attrs.align);
    };
    if (types[t].complete)
        check_alignment();
    else
        pending.push_back(check_alignment);
    if (global)
        p.globals.push_back(id);
    else {
        local(id);
        if (a.result)
            scopes.back().result = id;
    }
}

void Checker::condition(ExprId e) {
    auto t = expression(e);
    if (t != error_type && t != never_type && !types[t].condition())
        d.report(D::err_condition, where(e), {types[t].name});
    check_read(e);
}

void Checker::statement(StmtId id, bool scope) {
    poll(req.cancellation);
    auto &s = tree.statements[id];
    auto &info = p.stmt(id);
    switch (s.kind) {
    case Stmt::Block:
        if (scope)
            scopes.emplace_back();
        for (auto child : s.statements)
            statement(child);
        if (scope)
            scopes.pop_back();
        break;
    case Stmt::Binding:
        check_variable(s.binding);
        info.symbol = p.binding(s.binding);
        break;
    case Stmt::If:
        info.attrs = attributes(s.attributes, On::Branch);
        info.else_attrs = attributes(s.else_attributes, On::Branch);
        condition(s.expr);
        statement(s.body);
        if (s.otherwise)
            statement(s.otherwise);
        break;
    case Stmt::While:
    case Stmt::For:
        info.attrs = attributes(s.attributes, On::Loop);
        scopes.emplace_back();
        if (s.init)
            statement(s.init);
        if (s.expr)
            condition(s.expr);
        for (auto e : s.updates) {
            expression(e);
            p.expr(e).transfer = Transfer::Discard;
        }
        ++loops;
        statement(s.body);
        --loops;
        scopes.pop_back();
        break;
    case Stmt::Break:
    case Stmt::Continue:
        if (!loops)
            d.report(D::err_loop_control, s.span, {s.kind == Stmt::Break ? "break" : "continue"});
        break;
    case Stmt::Return: {
        auto &f = symbols[function];
        auto result = types[f.type].signature.result;
        auto marked = result_local();
        info.result = marked;
        if (result == never_type || bool(s.expr) == (result == void_type)) {
            d.report(D::err_return, s.span,
                     {s.expr ? "a value" : "without a value", types[result].name});
            break;
        }
        if (marked) {
            if (s.expr)
                expression(s.expr, result);
            if (!s.expr || tree.exprs[s.expr].kind != Expr::Symbol ||
                p.expr(s.expr).symbol != marked)
                d.report(D::err_result_return, s.span, {symbols[marked].name})
                    .note(D::note_declaration, symbols[marked].span, {symbols[marked].name});
        } else if (s.expr) {
            auto sig = p.definition(function).type;
            if (sig)
                requirements[s.expr.index] = tree.types[sig].span;
            transfer(s.expr, result);
        }
        break;
    }
    case Stmt::Drop: {
        auto root = lookup(syntax::Path{{s.root}});
        if (root) {
            auto &v = symbols[root];
            if (!v.tracked() || !v.mut || v.borrowed())
                d.report(D::err_drop_target, s.root.span)
                    .note(D::note_declaration, v.span, {v.name});
            info.symbol = root;
        }
        break;
    }
    case Stmt::Expression:
        active_statement = s.expr;
        expression(s.expr);
        p.expr(s.expr).transfer = Transfer::Discard;
        active_statement = {};
        break;
    case Stmt::Error:
        break;
    }
}

bool Checker::constant_default(TypeId id) const {
    auto &t = types[id];
    if (t.advanced)
        return false;
    if (t.kind == Kind::Array)
        return constant_default(t.element);
    if (t.kind != Kind::Record || t.foreign)
        return true;
    auto init = p.default_init(id);
    return init && constant_init(init);
}
bool Checker::constant_init(SymbolId id) const {
    auto &f = symbols[id];
    auto &t = types[f.owner];
    if (t.advanced || !f.attrs.fieldwise)
        return false;
    for (auto &init : f.initializers) {
        if (init.parameter)
            continue;
        auto field = init.field ? symbols[init.field].type : t.base;
        if (init.value ? !is_constant(init.value) : !constant_default(field))
            return false;
    }
    return true;
}
bool Checker::is_constant(ExprId id) const {
    auto &h = p.expr(id);
    auto &e = tree.exprs[id];
    switch (h.op) {
    case Op::Value:
    case Op::String:
    case Op::Function:
    case Op::Layout:
        return true;
    case Op::Address: {
        auto &arg = p.expr(e.args[0]);
        return arg.symbol && symbols[arg.symbol].kind == SymbolKind::Global;
    }
    case Op::Cast: {
        auto &child = p.expr(e.args.front());
        return types[h.type].callable() &&
               (child.op == Op::Function || (child.op == Op::Value && child.type == h.type));
    }
    case Op::Construct:
        if (!constant_init(h.symbol))
            return false;
        return std::all_of(e.args.begin() + 1, e.args.end(),
                           [&](auto arg) { return is_constant(arg); });
    case Op::Old:
    case Op::Array:
    case Op::Binary:
    case Op::Unary:
        return std::all_of(e.args.begin(), e.args.end(),
                           [&](auto arg) { return is_constant(arg); });
    default:
        return false;
    }
}

void Checker::check_global_initializers() {
    for (auto id : p.globals) {
        auto &g = symbols[id];
        auto value = p.definition(id).value;
        g.constant = g.attrs.noinit || (value ? is_constant(value) : constant_default(g.type));
        if (!p.entry && (!g.constant || types[g.type].advanced))
            d.report(D::err_global_startup, g.span, {g.name, !g.constant ? "startup" : "shutdown"});
    }
}
} // namespace huc::front

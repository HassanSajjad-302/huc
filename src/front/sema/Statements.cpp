#include "front/sema/Checker.h"
#include <algorithm>

namespace huc::front {
using syntax::Decl;
using syntax::Expr;
using syntax::Stmt;

void Checker::check_variable(DeclId key, bool global) {
    auto &decl = tree.decls[key];
    auto &written = tree.types[decl.type];
    if (written.inferred && decl.value) {
        auto &value = tree.exprs[decl.value];
        TypeId hint;
        if (written.kind == syntax::Type::Array && value.kind == Expr::Array &&
            written.count.text == "auto" && !tree.types[written.element].inferred)
            hint = array_type(type(written.element), value.args.size(), written.span);
        auto actual = expression(decl.value, hint);
        if (d.stopped())
            return;
        infer(decl.type, actual);
        if (d.stopped())
            return;
    }
    auto t = type(decl.type);
    if (d.stopped())
        return;
    auto a = attributes(decl.attributes, global ? On::Global : On::Local);
    if (a.noinit && (decl.value || (global && !decl.mut)))
        d.report(D::err_noinit, decl.name.span, {global ? "this global" : "an initialized local"});
    if (a.result) {
        auto &fn = symbols[function];
        if (auto other = result_local())
            d.report(D::err_result_overlap, decl.name.span, {decl.name.text, symbols[other].name})
                .note(D::note_declaration, symbols[other].span, {symbols[other].name});
        if (t != types[fn.type].signature.result || !types[t].object())
            d.report(D::err_result_declaration, decl.name.span,
                     {decl.name.text, "expected exactly the function's result type"})
                .note(D::note_required_type, fn.span,
                      {types[types[fn.type].signature.result].name});
    }
    require_object(t, decl.name.span, global ? "global" : "local");
    // A global may refer to its own storage when forming an address.
    // Local lookup still sees the outer binding until initialization ends.
    SymbolId id;
    if (global)
        id = declare(key, SymbolKind::Global, t);
    if (decl.value) {
        requirements[decl.value.index] = tree.types[decl.type].span;
        transfer(decl.value, t);
    } else if (!a.noinit) {
        if (!decl.mut)
            d.report(D::err_initializer_required, decl.name.span, {decl.name.text});
        else
            check_default(t, decl.name.span);
    }
    if (!global)
        id = declare(key, SymbolKind::Local, t);
    symbols[id].attrs = a;
    auto &ty = types[t];
    if (a.align && a.align < ty.align)
        d.report(D::err_alignment, decl.name.span,
                 {std::to_string(a.align), ty.name, req.target.triple});
    symbols[id].alignment = std::max(ty.align, a.align);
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
    if (t != never_type && !types[t].condition())
        d.report(D::err_condition, where(e), {types[t].name});
    check_read(e);
}

void Checker::statement(StmtId id, bool scope) {
    if (d.stopped())
        return;
    poll(req.cancellation);
    auto &s = tree.statements[id];
    auto &info = p.stmt(id);
    switch (s.kind) {
    case Stmt::Block:
        if (scope)
            scopes.emplace_back();
        collect_labels(id);
        for (auto child : s.statements)
            statement(child);
        if (scope)
            scopes.pop_back();
        break;
    case Stmt::Binding:
        check_variable(s.binding);
        info.symbol = p.binding(s.binding);
        // A for initializer has a scope of its own outside the body.
        if (scopes.back().declarations.empty())
            scopes.back().declarations.push_back(s.binding);
        ++scopes.back().seen;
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
        loops.push_back(id);
        statement(s.body);
        loops.pop_back();
        scopes.pop_back();
        break;
    case Stmt::Switch:
        switch_statement(id);
        break;
    case Stmt::Goto:
    case Stmt::Break:
    case Stmt::Continue:
        jump(id);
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
            expression(s.expr, result);
            if (tree.exprs[s.expr].kind != Expr::Symbol || p.expr(s.expr).symbol != marked)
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
        info.symbol = lifetime_target(s.expr, D::err_drop_target);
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

} // namespace huc::front

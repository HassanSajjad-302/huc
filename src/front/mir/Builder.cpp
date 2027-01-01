#include "front/mir/Builder.h"
#include <algorithm>

namespace huc::mir {
using front::SymbolKind;
using front::Transfer;
using syntax::Stmt;

namespace {
Span closing_brace(Span block) {
    return {block.file, block.end - 1, block.end};
}
} // namespace

Instruction &Builder::emit(Code code, Span site, PlaceId dest, PlaceId a, PlaceId b) {
    if (!open())
        current = block(); // e.g. an operand after a call returning never
    // Split only parts whose automatic cleanup can change independently.
    if (code == Code::Relocate || code == Code::DropIfActive || code == Code::Drop ||
        code == Code::SetActive || code == Code::Deactivate) {
        auto id = code == Code::Relocate ? a : dest;
        while (id && body.places[id].parent && !tracked(id)) {
            body.places[id].tracked = true;
            id = body.places[id].parent;
        }
    }
    return body.blocks[current].instructions.emplace_back(Instruction{code, site, dest, a, b});
}
void Builder::end(Terminator term) {
    if (open())
        body.blocks[current].end = std::move(term);
}
void Builder::jump(BlockId target, Span span, unsigned unroll) {
    end({End::Jump, span, {}, target, {}, 0, unroll});
}
void Builder::branch(PlaceId cond, BlockId yes, BlockId no, Span span, ExprId selector, int hint) {
    end({End::Branch, span, cond, yes, no, hint, 0, selector});
}
PlaceId Builder::add(TypeId t, Storage kind, Span span, SymbolId sym, bool tracked) {
    auto id = body.places.add({t, kind, span, sym, types[t].align, tracked});
    if (tracked)
        emit(Code::Live, span, id);
    return id;
}
PlaceId Builder::local(SymbolId sym, Storage storage) {
    auto &s = p.symbols[sym];
    auto id = add(s.type, storage, s.span, sym, !s.borrowed());
    // A borrowed receiver has a state too. Its caller owns the cleanup.
    if (s.borrowed() && types[s.type].advanced)
        body.places[id].tracked = true;
    body.places[id].align = std::max(s.alignment, types[s.type].align);
    body.places[id].fixed_once = s.attrs.noinit && !s.mut;
    body.bindings.emplace(sym, id);
    if (!s.borrowed())
        scopes.back().push_back(id);
    return id;
}
PlaceId Builder::temporary(TypeId t, Span span, bool owned) {
    return add(t, Storage::Temporary, span, {}, owned && types[t].advanced);
}
void Builder::activate(PlaceId id, Span site) {
    if (direct(id))
        emit(Code::Activate, site, id);
}
void Builder::end_lifetime(PlaceId id, Span site) {
    if (direct(id))
        emit(Code::Deactivate, site, id);
}
void Builder::clean(PlaceId id, Span site) {
    if (!tracked(id))
        return;
    emit(Code::DropIfActive, site, id);
    emit(Code::Dead, site, id);
}
void Builder::exit_scopes(size_t keep, Span site, PlaceId exclude) {
    for (auto i = scopes.size(); i > keep; --i) {
        auto &locals = scopes[i - 1];
        for (auto it = locals.rbegin(); it != locals.rend(); ++it)
            if (*it != exclude)
                clean(*it, site);
    }
}
void Builder::begin_expression(ExprId id) {
    if (!temporaries.empty() || !saved.empty())
        throw CompilerError("MIR", "nested full expression", span(id));
    p.each_old(id, [&](ExprId marker, ExprId operand) {
        auto slot = temporary(p.expr(marker).type, span(marker), true);
        build(operand, slot);
        activate(slot, span(marker));
        if (tracked(slot))
            temporaries.push_back(slot);
        saved[marker] = slot;
    });
}
void Builder::finish_expression(Span where) {
    for (auto i = temporaries.rbegin(); i != temporaries.rend(); ++i)
        clean(*i, where);
    temporaries.clear();
    saved.clear();
}
PlaceId Builder::condition(ExprId id) {
    begin_expression(id);
    auto v = value(id);
    finish_expression(span(id));
    return v;
}

void Builder::statement(StmtId id) {
    auto &s = tree.statements[id];
    auto &h = p.stmt(id);
    const auto extent = body.statements.size();
    body.statements.push_back({id, current, {}, {}});
    switch (s.kind) {
    case Stmt::Block: {
        scopes.emplace_back();
        // Reserve entries before emitting any forward jumps. A label can
        // make a statement reachable again after an unconditional exit.
        for (auto child : s.statements)
            if (tree.statements[child].label)
                labels.emplace(child, block());
        for (auto child : s.statements) {
            auto &stmt = tree.statements[child];
            if (stmt.label) {
                auto target = labels.at(child);
                jump(target, stmt.label.span);
                current = target;
            } else if (!open()) {
                current = block();
            }
            statement(child);
        }
        if (open())
            exit_scopes(scopes.size() - 1, closing_brace(s.span));
        scopes.pop_back();
        break;
    }
    case Stmt::Binding: {
        auto &var = p.symbols[h.symbol];
        auto &decl = p.definition(h.symbol);
        auto place = local(h.symbol, var.attrs.result ? Storage::Result : Storage::Local);
        if (var.attrs.noinit)
            break;
        if (decl.value) {
            begin_expression(decl.value);
            build(decl.value, place);
            activate(place, s.span);
            finish_expression(s.span);
        } else {
            default_init(place, s.span);
            activate(place, s.span);
        }
        break;
    }
    case Stmt::Expression:
        begin_expression(s.expr);
        value(s.expr);
        finish_expression(s.span);
        break;
    case Stmt::If:
        handle_if(id);
        break;
    case Stmt::For:
    case Stmt::While:
        handle_loop(id);
        break;
    case Stmt::Switch:
        handle_switch(id);
        break;
    case Stmt::Goto:
        for (auto it = h.leaving.rbegin(); it != h.leaving.rend(); ++it)
            clean(body.bindings.at(*it), s.span);
        jump(labels.at(h.target), s.span);
        break;
    case Stmt::Break:
    case Stmt::Continue: {
        auto loop = std::find_if(loops.rbegin(), loops.rend(),
                                 [&](auto &candidate) { return candidate.statement == h.target; });
        if (loop == loops.rend())
            throw CompilerError("MIR", "missing enclosing loop for exit", s.span);
        exit_scopes(loop->keep, s.span);
        jump(s.kind == Stmt::Break ? loop->exit : loop->update, s.span);
        break;
    }
    case Stmt::Return:
        handle_return(id);
        break;
    case Stmt::Drop: {
        auto target = place(s.expr, true);
        if (types[type(target)].advanced) {
            emit(Code::Use, span(s.expr), target).text = "drop";
            emit(Code::Drop, s.span, target);
        }
        break;
    }
    case Stmt::Error:
        throw CompilerError("MIR", "invalid syntax reached lowering", s.span);
    }
    if (open())
        body.statements[extent].end = current;
}

void Builder::handle_if(StmtId id) {
    auto &s = tree.statements[id];
    auto &h = p.stmt(id);
    auto yes = block(), no = block(), merge = block();
    auto cond = condition(s.expr);
    int hint = h.attrs.likely || h.else_attrs.unlikely   ? 1
               : h.attrs.unlikely || h.else_attrs.likely ? -1
                                                         : 0;
    branch(cond, yes, no, span(s.expr), s.expr, hint);
    current = yes;
    statement(s.body);
    jump(merge, closing_brace(tree.statements[s.body].span));
    current = no;
    if (s.otherwise)
        statement(s.otherwise);
    jump(merge, closing_brace(s.span));
    current = merge;
}

void Builder::handle_switch(StmtId id) {
    auto &s = tree.statements[id];
    auto &arms = p.stmt(id).arms;
    // Save the scalar value and finish the full expression before dispatch.
    auto selector = condition(s.expr);
    auto join = block();
    Terminator dispatch{End::Switch, s.span.through(span(s.expr)), selector};
    dispatch.selector = s.expr;
    for (auto &arm : arms) {
        int hint = arm.attrs.likely ? 1 : arm.attrs.unlikely ? -1 : 0;
        if (arm.values.empty()) {
            dispatch.yes = block();
            dispatch.likely = hint;
        } else
            dispatch.arms.push_back({block(), arm.values, hint});
    }
    auto start = current;
    end(std::move(dispatch));
    auto &term = body.blocks[start].end;
    for (size_t i = 0; i < s.arms.size(); ++i) {
        current = i == term.arms.size() ? term.yes : term.arms[i].target;
        statement(s.arms[i].body);
        jump(join, closing_brace(s.arms[i].span));
    }
    current = join;
}

void Builder::handle_loop(StmtId id) {
    auto &s = tree.statements[id];
    auto &attrs = p.stmt(id).attrs;
    auto header = block(), body_block = block(), update = block(), exit = block();
    body.statements.back().update = update;
    scopes.emplace_back();
    if (s.init)
        statement(s.init);
    auto head = Span{s.span.file, s.span.begin, tree.statements[s.body].span.begin};
    jump(header, head);
    current = header;
    if (s.expr) {
        auto v = condition(s.expr);
        branch(v, body_block, exit, span(s.expr), s.expr,
               attrs.likely     ? 1
               : attrs.unlikely ? -1
                                : 0);
    } else
        jump(body_block, head);
    loops.push_back({exit, update, scopes.size(), id});
    current = body_block;
    statement(s.body);
    jump(update, closing_brace(s.span));
    loops.pop_back();
    current = update;
    for (auto e : s.updates) {
        begin_expression(e);
        value(e);
        finish_expression(span(e));
    }
    jump(header, closing_brace(s.span), attrs.unroll);
    current = exit;
    exit_scopes(scopes.size() - 1, closing_brace(s.span));
    scopes.pop_back();
}

void Builder::handle_return(StmtId id) {
    auto &s = tree.statements[id];
    auto marked = p.stmt(id).result;
    PlaceId exclude;
    if (marked) {
        exclude = body.bindings.at(marked);
        emit(Code::Observe, s.span, exclude).text = "return";
        end_lifetime(exclude, s.span);
    } else if (s.expr) {
        begin_expression(s.expr);
        build(s.expr, body.result);
        finish_expression(s.span);
    }
    exit_scopes(0, s.span, exclude);
    end({End::Return, s.span});
}

Body Builder::function(SymbolId id) {
    auto &f = p.symbols[id];
    auto &decl = p.definition(id);
    auto &signature = types[f.type].signature;
    body.symbol = id;
    body.span = decl.span;
    if (signature.result != front::void_type && signature.result != front::never_type)
        body.result = add(signature.result, Storage::Result, decl.span);
    for (auto param : f.params) {
        auto &v = p.symbols[param];
        if (f.attrs.fieldwise && !v.borrowed())
            continue;
        auto slot = local(param, v.borrowed() ? Storage::Receiver : Storage::Parameter);
        activate(slot, v.span);
        body.params.push_back(slot);
    }
    if (decl.kind == syntax::Decl::Constructor)
        initialize_fields(id);
    if (f.attrs.fieldwise && decl.kind == syntax::Decl::Copy) {
        auto src = body.params.front();
        auto &t = types[f.owner];
        if (t.base)
            copy(subobject(body.result, t.base, 0, f.span), subobject(src, t.base, 0, f.span),
                 f.span);
        set_table(body.result, f.span);
        for (auto sym : t.fields) {
            if (p.symbols[sym].name != "_")
                copy(field(body.result, sym, f.span), field(src, sym, f.span), f.span);
        }
        end({End::Return, f.span});
    } else {
        if (decl.body)
            statement(decl.body);
        if (open()) {
            auto exit = decl.body ? tree.statements[decl.body].span : f.span;
            if (decl.body)
                exit.begin = exit.end - 1;
            exit_scopes(0, exit);
            if (signature.result == front::void_type)
                end({End::Return, exit});
            else
                end({End::Fallthrough, decl.span});
        }
    }
    if (f.borrowed() && tracked(body.params.front()))
        for (uint32_t i = 0; i < body.blocks.size(); ++i) {
            auto &bb = body.blocks[BlockId{i}];
            if (bb.end.kind == End::Return) {
                auto &use = bb.instructions.emplace_back(
                    Instruction{Code::Observe, bb.end.span, body.params.front()});
                use.text = decl.kind == syntax::Decl::Drop ? "destroy" : "return with";
            }
        }
    return std::move(body);
}

Body Builder::startup(bool shutdown) {
    body.role = shutdown ? Role::Shutdown : Role::Startup;
    if (shutdown) {
        for (auto i = p.globals.rbegin(); i != p.globals.rend(); ++i) {
            auto &s = p.symbols[*i];
            if (types[s.type].advanced)
                emit(Code::Drop, s.span, variable(*i, s.span));
        }
    } else {
        for (auto sym : p.globals) {
            auto &s = p.symbols[sym];
            if (s.constant)
                continue;
            auto &decl = p.definition(sym);
            auto target = variable(sym, s.span);
            if (decl.value) {
                begin_expression(decl.value);
                build(decl.value, target);
                finish_expression(s.span);
            } else
                default_init(target, s.span);
        }
    }
    end({End::Return, {}});
    return std::move(body);
}

static bool append_body(Unit &result, Body body, Program &p, const Sources &sources,
                        Diagnostics &diags, std::stop_token cancel) {
    poll(cancel);
    verify(body, p);
    if (!check(body, p, diags))
        return false;
    verify(body, p);
    elaborate(body, p);
    verify(body, p);
    if (!check_lifetimes(body, p, sources, diags, cancel))
        return false;
    if (body.role == Role::Function)
        result.functions.emplace(body.symbol, result.bodies.size());
    if (body.role == Role::Destructor)
        result.destructors.emplace(body.destroyed, result.bodies.size());
    result.bodies.push_back(std::move(body));
    return true;
}

bool append_function(Unit &unit, Program &p, SymbolId id, const Sources &sources, Diagnostics &d,
                     std::stop_token cancel) {
    return append_body(unit, Builder(p, sources, d).function(id), p, sources, d, cancel);
}
bool append_destructor(Unit &unit, Program &p, TypeId id, const Sources &sources, Diagnostics &d,
                       std::stop_token cancel) {
    return append_body(unit, Builder(p, sources, d).destructor(id), p, sources, d, cancel);
}
Unit lower(Program &p, const Sources &sources, Diagnostics &diags, std::stop_token cancel) {
    Unit result;
    if (diags.stopped())
        return result;
    for (auto id : p.functions) {
        auto &f = p.symbols[id];
        if (f.attrs.abstract || !f.definition)
            continue;
        if (!append_function(result, p, id, sources, diags, cancel))
            return result;
    }
    for (uint32_t i = 0; i < p.types.size(); ++i) {
        auto &type = p.types[TypeId{i}];
        if (type.advanced && type.complete &&
            !append_destructor(result, p, TypeId{i}, sources, diags, cancel))
            return result;
    }
    if (p.entry) {
        for (bool shutdown : {false, true}) {
            auto b = Builder(p, sources, diags).startup(shutdown);
            if ((!b.blocks[BlockId{0}].instructions.empty() || b.blocks.size() > 1) &&
                !append_body(result, std::move(b), p, sources, diags, cancel))
                return result;
        }
    }
    check_inline_calls(result, p, diags);
    return result;
}
} // namespace huc::mir

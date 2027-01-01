#include "huc1/Workspace.h"
#include "llvm/ADT/ScopeExit.h"
#include <algorithm>
namespace huc::stage {
using Form = Binding::Form;

Binding Session::compiler_value(View v, Context &ctx, std::string type) {
    if (diag.stopped() || v.empty())
        return {};
    size_t used;
    auto saved = find(ctx, v, used);
    bool code = type == "meta::Code" || (saved && saved->form == Form::Code && used == v.size()) ||
                ((v[0] == "#" || at(v, 2, "local")) && !at(v, v.size() - 3, "render"));
    if (code) {
        if (!type.empty() && type != "auto" && type != "meta::Code") {
            diag.report(D::err_insertion_type, span(v), {type});
            return {};
        }
        return fragment(v, ctx);
    }
    if (type.starts_with("meta::")) {
        diag.report(D::err_builder_storage, span(v), {type, "let1"});
        return {};
    }
    return evaluate(v, ctx, type, false, true);
}

void Session::build_fragment(const Definition &fn, Context &ctx, std::vector<Operand> &actual,
                             Binding &out, const Token &site) {
    Evaluation chain(*this);
    if (execution.depth >= 512) {
        diag.report(D::err_eval_call_depth, site.site, {fn.name.text});
        return;
    }
    ++execution.depth;
    auto unwind = llvm::scope_exit([&] { --execution.depth; });
    if (fn.forward) {
        diag.report(D::err_generic_definition, site.site, {fn.name.text, fn.name.text});
        return;
    }
    if (fn.body.size() < 2) {
        expected(site.site, "a builder body");
        return;
    }
    ctx.compiler_body = true;
    ctx.scope = Context::Scope::Block;
    ctx.visibility = fn.order;
    ctx.builder = true;
    ctx.on_return = std::make_shared<std::vector<Bound>>();
    ctx.builder_name = fn.name.text;
    workspace->handles();
    if (diag.stopped())
        return;
    size_t cursor = 0;
    bool needs_block = false;
    auto capture = [&](Operand &a, std::string type, std::string name, Span position) {
        Binding b{Form::Capture};
        b.type = type;
        b.site = position;
        b.name = name;
        b.tokens = a.words;
        b.parameter = true;
        if (a.identity && type != a.type && !a.literal) {
            auto target = workspace->resolve(fn.module, type, position);
            if (target)
                type = workspace->spelling(target);
            b.type = type;
            b.identity = target;
        }
        if (type != a.type && !a.literal && !(a.type.empty() && type.ends_with('*'))) {
            diag.report(D::err_expr_type, span(a.words), {a.type, type})
                .note(D::note_required_type, position, {type});
            return b;
        }
        if (a.literal && type != a.type && !b.tokens.empty()) {
            auto &last = b.tokens.back();
            last.text += type;
        }
        if (type.ends_with("*"))
            ctx.permissions[name] = type.starts_with("mut ");
        return b;
    };
    for (auto &p : fn.parameters) {
        auto b = std::make_shared<Binding>();
        auto type = compact(p.type);
        if (type == "meta::Block") {
            if (&p != &fn.parameters.front()) {
                diag.report(D::err_block_parameter, p.name.site,
                            {"the caller block must be first"});
                return;
            }
            b->form = Form::Block;
            b->type = type;
            needs_block = true;
        } else if (auto it = ctx.locals.find(type);
                   it != ctx.locals.end() && it->second->form == Form::List) {
            b->form = Form::List;
            for (auto &elem : it->second->entries) {
                if (cursor >= actual.size()) {
                    diag.report(D::err_builder_call, site.site, {fn.name.text, "missing capture"});
                    return;
                }
                auto n = p.name.text + "_" + std::to_string(b->entries.size());
                b->entries.push_back(capture(actual[cursor++], elem.type, n, p.name.site));
                ctx.locals[n] = std::make_shared<Binding>(b->entries.back());
            }
        } else {
            if (cursor >= actual.size()) {
                diag.report(D::err_builder_call, site.site, {fn.name.text, "missing argument"});
                return;
            }
            auto &a = actual[cursor++];
            if (type == "meta::Name") {
                if (a.supplied && a.supplied->form == Form::Name && a.supplied->parameter)
                    *b = *a.supplied;
                else if (a.words.size() == 2 && a.words[0] == "." && a.words[1] != "_") {
                    b->type = type;
                    b->form = Form::Name;
                    b->tokens = {a.words[1]};
                } else {
                    diag.report(D::err_builder_call, site.site,
                                {fn.name.text, "expected a name literal"});
                    return;
                }
            } else if (type == "meta::Code") {
                if (!a.supplied || a.supplied->form != Form::Code || a.supplied->needs_block) {
                    diag.report(D::err_block_substitution, site.site,
                                {"a code argument must be independent of a caller block"});
                    return;
                }
                *b = *a.supplied;
            } else {
                if (type.starts_with("mut?")) {
                    auto inner = Session::type(View(p.type).subspan(2), ctx);
                    type = (a.type.starts_with("mut ") ? "mut " : "") + inner;
                } else
                    type = Session::type(p.type, ctx);
                *b = capture(a, type, p.name.text, p.name.site);
            }
        }
        if (diag.stopped())
            return;
        b->name = p.name.text;
        b->site = p.name.site;
        b->parameter = true;
        b->id = declare(StageSymbol::Kind::Capture, p.name, b->type);
        ctx.locals[p.name.text] = b;
        ctx.current_scope.insert(p.name.text);
    }
    if (cursor != actual.size()) {
        diag.report(D::err_builder_call, site.site, {fn.name.text, "too many arguments"});
        return;
    }
    if (auto it = state.specializations.find(ctx.origin); it != state.specializations.end())
        it->second.permissions = ctx.permissions;
    enter(CompilerFrame::Kind::Builder, fn.name.text, site.site, fn.name.site, ctx.origin,
          visible_values(ctx));
    // Prepare captures and insertion sites first. The resulting private
    // function runs on final MIR, including ordinary control flow, helpers,
    // constructors, temporaries and cleanup.
    Tokens body;
    auto base = handles.size();
    prepare(View(fn.body).subspan(1, fn.body.size() - 2), ctx, body);
    if (!diag.stopped()) {
        Text source;
        source.append("() -> meta::Code {", fn.name.site, ctx.origin);
        source.append(body);
        source.append("}", fn.body.back().site, ctx.origin);
        auto id = workspace->expression(std::move(source), ctx, site.site);
        if (id && !diag.stopped()) {
            auto ports = compiler_storage;
            auto result = execute(id, ctx, ports, {}, false, true);
            if (!diag.stopped()) {
                auto code = read_handle(result.value, Form::Code, site.site);
                if (code.needs_block && !needs_block)
                    diag.report(D::err_block_substitution, site.site,
                                {"the returning builder has no block parameter"});
                if (!diag.stopped()) {
                    out = std::move(code);
                    out.tokens = flatten(out);
                    out.needs_block = needs_block;
                    stop(StageStop::Kind::Return, site.site);
                }
            }
        }
    }
    cleanup(ctx.module, *ctx.on_return);
    cleanup(ctx.module, ctx.owned);
    while (handles.size() > base)
        handles.pop_back();
    if (evaluating == 1 && !diag.stopped())
        check_heap(site.site);
    leave(site.site);
}
} // namespace huc::stage

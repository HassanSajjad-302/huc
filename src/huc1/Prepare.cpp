#include "huc1/Workspace.h"
#include <algorithm>
#include <utility>

namespace huc::stage {
Bound Session::find(Context &ctx, View v, size_t &count) {
    count = 1;
    auto &m = inputs.modules[ctx.source()];
    if (v.empty())
        return {};
    auto use = [&](Bound b) {
        // What a builder got from its caller is no variable.
        variable_uses += b && !b->binder && !b->parameter;
        return b;
    };
    auto local = ctx.names.binding(v[0].text);
    if (at(v, 1, "::")) {
        if (v[0] == "c")
            return {};
        if (local && local->form == Binding::Form::Type)
            return use(local);
    } else {
        if (ctx.names.runtime(v[0].text))
            return {};
        if (local)
            return use(local);
    }
    auto module = inputs.modules[ctx.module].name;
    if (v.size() >= 3 && at(v, 1, "::")) {
        if (auto found = m.aliases.find(v[0].text); found != m.aliases.end()) {
            module = inputs.modules[found->second].name;
            count = 3;
        } else {
            std::string path = v[0].text;
            for (size_t i = 1; at(v, i, "::") && i + 1 < v.size(); i += 2) {
                if (m.visible.contains(path)) {
                    module = path;
                    count = i + 2;
                }
                path += "." + v[i + 1].text;
            }
        }
    }
    auto &n = v[count - 1];
    auto it = globals.find(module + "::" + n.text);
    auto &owner = inputs.modules[inputs.names.at(module)];
    if (it == globals.end() && !owner.compiler_names.contains(n.text))
        return {};
    if (module != m.name) {
        if (!owner.declarations.contains(n.text) || !owner.declarations.at(n.text)) {
            diag.report(D::err_private_name, n.site, {n.text, owner.name});
            return {};
        }
    }
    return use(it == globals.end() ? fallback(owner, n) : it->second);
}

void Session::rewrite(View v, Context &ctx, Tokens &out) {
    auto &m = inputs.modules[ctx.source()];
    size_t keyword = at(v, 0, "pub") ? 1 : 0;
    size_t declaration_name = v.size();
    if (at(v, keyword, "fn") || at(v, keyword, "let") || at(v, keyword, "type") ||
        at(v, keyword, "struct") || at(v, keyword, "enum") || at(v, keyword, "impl") ||
        at(v, keyword, "union")) {
        declaration_name = keyword + 1;
        if (at(v, declaration_name, "["))
            declaration_name = matching(v, declaration_name) + 1;
        if (at(v, declaration_name, "mut"))
            ++declaration_name;
    }
    for (size_t i = 0; i < v.size() && !diag.stopped();) {
        poll(request.cancellation);
        auto t = v[i];
        if (!t.origin)
            t.origin = ctx.origin;
        if (t.substitution) {
            auto &b = substitutions[t.substitution];
            t.text = b.form == Binding::Form::Type
                         ? workspace->spell(ctx.module, b.identity, t.site)
                         : materialize(b, ctx, t);
            if (!diag.stopped())
                out.push_back(std::move(t));
            ++i;
            continue;
        }
        if (t.callee) {
            if (!ctx.operand && !ctx.compiler_body && !ctx.evaluating && !ctx.type_query) {
                auto &owner = inputs.modules[deferred.at(t.callee).source->module];
                if (auto seen = m.visible.find(owner.name);
                    seen != m.visible.end() && !seen->second) {
                    diag.report(D::err_phase_import, t.site, {owner.name, "program code"});
                    return;
                }
                auto name = program_function(t.callee, t, "request for ");
                if (diag.stopped())
                    return;
                t.rename(name);
                t.callee = {};
            }
            out.push_back(std::move(t));
            ++i;
            continue;
        }
        if (t.bound && (!ctx.names.runtime(t.text) || ctx.names.runtime(t.text)->site != t.bound)) {
            diag.report(D::err_capture_scope, t.site, {t.text})
                .note(D::note_declaration, t.bound, {t.text});
            return;
        }
        if (i && (v[i - 1] == "[" || v[i - 1] == ",") &&
            (t == "align" || t == "pack" || t == "bits" || t == "unroll") && at(v, i + 1, "(")) {
            auto close = matching(v, i + 1);
            if (close < v.size() && close > i + 2 &&
                (close != i + 3 || v[i + 2].kind != Kind::Integer)) {
                auto count = integer_argument(v.subspan(i + 2, close - i - 2), ctx, t.text);
                if (diag.stopped())
                    return;
                out.push_back(t);
                out.push_back(v[i + 1]);
                out.push_back(std::move(count));
                out.push_back(v[close]);
                i = close + 1;
                continue;
            }
        }
        if (t == "[" && array_suffix(v, i, ctx)) {
            auto end = matching(v, i);
            if (end < v.size() && end > i + 1 &&
                (end > i + 2 ||
                 (v[i + 1] != "auto" && (v[i + 1].kind != Kind::Integer ||
                                         !syntax::parse_number(v[i + 1].text).suffix.empty())))) {
                auto count = integer_argument(v.subspan(i + 1, end - i - 1), ctx);
                if (diag.stopped())
                    return;
                out.push_back(t);
                out.push_back(std::move(count));
                out.push_back(v[end]);
                i = end + 1;
                continue;
            }
        }
        if (t == "@") {
            auto n = end_unary(v.subspan(i + 1), ctx);
            if (!n) {
                expected(t.site, "an expression after '@'");
                return;
            }
            auto range = v.subspan(i + 1, n);
            auto b = evaluate(range, ctx);
            if (diag.stopped())
                return;
            auto text = materialize(b, ctx, t);
            if (text.empty()) {
                diag.report(D::err_materialize, span(range), {b.type});
                return;
            }
            t.site = t.site.through(range.back().site);
            t.materialized = true;
            out.push_back(t.spell(text));
            i += n + 1;
            continue;
        }
        if (t.kind == Kind::Invalid) {
            diag.report(D::err_token, t.site, {t.text});
            return;
        }
        bool bare = !access(v, i);
        // The whole name belongs to C. Neither a binder called c nor a
        // HUC method or builtin with the final spelling can change it.
        if (bare && t == "c" && at(v, i + 1, "::") && i + 2 < v.size()) {
            if (ctx.definition.unit) {
                if (m.standard)
                    library_unit(m);
                if (diag.stopped())
                    return;
                t.written_c = true;
                workspace->check_c_name(ctx, v[i + 2]);
            }
            out.push_back(std::move(t));
            for (auto part : v.subspan(i + 1, 2)) {
                if (!part.origin)
                    part.origin = ctx.origin;
                out.push_back(std::move(part));
            }
            i += 3;
            continue;
        }
        if (t == "type_of" && at(v, i + 1, "(")) {
            auto end = matching(v, i + 1);
            if (end == v.size()) {
                expected(t.site, "')'");
                return;
            }
            if (end == i + 2) {
                diag.report(D::err_expected, v[end].site, {"an expression", "')'"});
                return;
            }
            if (ctx.evaluating) {
                auto name = type(v.subspan(i, end - i + 1), ctx);
                if (diag.stopped())
                    return;
                t.site = t.site.through(v[end].site);
                out.push_back(t.spell(name));
                i = end + 1;
                continue;
            }
            auto query = ctx;
            query.type_query = true;
            out.push_back(t);
            out.push_back(v[i + 1]);
            rewrite(v.subspan(i + 2, end - i - 2), query, out);
            out.push_back(v[end]);
            i = end + 1;
            continue;
        }
        if (bare && t == "meta" && at(v, i + 1, "::") &&
            (at(v, i + 2, "Code") || at(v, i + 2, "Block") || at(v, i + 2, "Name") ||
             at(v, i + 2, "Args"))) {
            bool code = at(v, i + 2, "Code") && ((ctx.evaluating && v.size() == 3) ||
                                                 (ctx.builder && at(v, keyword, "let") &&
                                                  i == declaration_name + 2 && at(v, i + 3, "=")));
            if (!code) {
                diag.report(D::err_builder_storage, t.site,
                            {"meta::" + v[i + 2].text, "this position"});
                return;
            }
        }
        if ((ctx.builder || ctx.evaluating || ctx.compiler_body) && bare && i != declaration_name) {
            if (auto used = builder_expression(v.subspan(i), ctx, out)) {
                i += used;
                continue;
            }
        }
        if (!bare && i && (v[i - 1] == "." || v[i - 1] == "->" || v[i - 1] == "::") &&
            method_names.contains(t.text) && (at(v, i + 1, "<") || at(v, i + 1, "("))) {
            if (auto used = method(v.subspan(i), ctx, out)) {
                i += used;
                continue;
            }
        }
        if ((t == "mut" && at(v, i + 1, "<")) ||
            (bare && t == "meta" && at(v, i + 1, "::") && at(v, i + 2, "is_writable"))) {
            if (auto n = permission(v.subspan(i), ctx, out)) {
                i += n;
                continue;
            }
        }
        if (bare && (ctx.evaluating || ctx.compiler_body) &&
            (t == "staged_file" || t == "staged_line") && at(v, i + 1, "(") && at(v, i + 2, ")")) {
            // The value is available only when HUC0 reads the printed
            // file. Keep the error behind actual compiler control flow.
            auto key = std::to_string(ctx.module.index) + "/" + t.text;
            if (!intrinsic_names.contains(key))
                intrinsic_names[key] =
                    builtin(ctx.module, t, {}, t == "staged_file" ? "c8*" : "u32",
                            [name = t.text](auto, Span site, Diagnostics &errors) {
                                errors.report(D::err_eval_staged_position, site, {name});
                                return interp::Value{};
                            });
            out.push_back(generated(t, intrinsic_names[key] + "()", Kind::Name));
            i += 3;
            continue;
        }
        if (bare && (t == "source_file" || t == "source_line") && at(v, i + 1, "(") &&
            at(v, i + 2, ")")) {
            check_position(t);
            if (diag.stopped())
                return;
            auto position = t.position ? t.position : t.site;
            auto &src = sources[position.file];
            auto pos = src.locate(position.begin);
            out.push_back(t.spell(t == "source_file" ? quote(src.logical_name)
                                                     : std::to_string(pos.line) + "u32"));
            i += 3;
            continue;
        }
        if (bare && t == "meta" && at(v, i + 1, "::") &&
            (at(v, i + 2, "allocate") || at(v, i + 2, "deallocate") || at(v, i + 2, "error"))) {
            i += operation(v.subspan(i), ctx, out);
            continue;
        }
        if (bare && t == "meta" && at(v, i + 1, "::") && at(v, i + 2, "for_program")) {
            size_t pos = i + 3;
            if (at(v, pos, "<") && at(v, pos + 1, ">"))
                pos += 2;
            if (at(v, pos, "(") && at(v, pos + 1, ")")) {
                out.push_back(t.spell(ctx.compiler_body ? "false" : "true"));
                i = pos + 2;
                continue;
            }
        }
        if (i != declaration_name && t.kind == Kind::Name && bare &&
            !(i && at(v, i - 1, "label"))) {
            if (ctx.selecting_variable && ctx.scope == Context::Scope::Module &&
                !selecting.empty() && !at(v, i + 1, "<") &&
                instances.at(selecting.back()).family == m.name + "::" + t.text) {
                out.push_back(t.spell(selecting.back()));
                ++i;
                continue;
            }
            size_t n;
            if (auto b = find(ctx, v.subspan(i), n)) {
                if (b->binder && b->form == Binding::Form::Value &&
                    (at(v, keyword, "let") && i == declaration_name + 2 && at(v, i - 1, ":"))) {
                    diag.report(D::err_binder_kind, t.site, {b->name, "a type", b->type + " value"})
                        .note(D::note_declaration, b->site, {b->name});
                    return;
                }
                bool constant = i && (v.front() == "case" || v[i - 1] == "case");
                if (constant && b->form == Binding::Form::Value && !literal(*b).empty()) {
                    if (b->id)
                        state.symbols[b->id].uses.push_back(t.site);
                    out.push_back(t.spell(literal(*b)));
                    i += n;
                    continue;
                }
                i += expand_binding(v.subspan(i), ctx, out, b, n);
                continue;
            }
            if (!after.empty() && pending_name(v.subspan(i), ctx))
                return;
            if (!library.empty()) {
                auto ref = reference(ctx, v.subspan(i));
                if (inputs.modules[ref.module].standard) {
                    demand(ref, ctx, t.site);
                    if (diag.stopped())
                        return;
                }
            }
            if (!ctx.local_at(v, i)) {
                auto ref = reference(ctx, v.subspan(i));
                if (!groups.contains(ref.key) && !workspace->program.registry.contains(ref.key) &&
                    groups.contains("#" + ref.key) &&
                    (at(v, i + ref.offset + 1, "(") || at(v, i + ref.offset + 1, "<"))) {
                    auto &builder = groups.at("#" + ref.key).definitions.front();
                    diag.report(D::err_builder_call, v[i + ref.offset].site,
                                {builder.name.text, "the call needs a leading '#'"})
                        .note(D::note_declaration, builder.name.site, {builder.name.text});
                    return;
                }
            }
            if (auto used = resolve(v.subspan(i), ctx, out)) {
                i += used;
                continue;
            }
            // An unknown family must be diagnosed before HUC0 sees
            // its angle list as comparisons. A known ordinary value can
            // still be the left operand of <, even next to a comma.
            auto ref = reference(ctx, v.subspan(i));
            auto open = i + ref.offset + 1;
            if (at(v, open, "<") && !opens_angles(v, open, ctx) && t != "meta" && t != "c" &&
                !ctx.local_at(v, i) && !ctx.names.binding(t.text) && !groups.contains(ref.key) &&
                !workspace->program.registry.contains(ref.key) &&
                !inputs.modules[ref.module].declarations.contains(v[open - 1].text)) {
                auto end = matching(v, open);
                if (end < v.size() &&
                    (at(v, end + 1, "(") || ref.offset || (i && v[i - 1] == ":"))) {
                    diag.report(D::err_unknown_name, v[open - 1].site,
                                {spelling(v.subspan(i, ref.offset + 1))});
                    return;
                }
            }
            if (at(v, i + 1, "::") && v.size() > i + 2) {
                std::string path = t.text;
                size_t n = 0;
                ModuleId target;
                if (auto alias = m.aliases.find(path); alias != m.aliases.end()) {
                    target = alias->second;
                    n = 1;
                } else {
                    for (size_t j = i + 1; at(v, j, "::") && j + 1 < v.size(); j += 2) {
                        if (inputs.names.contains(path)) {
                            target = inputs.names.at(path);
                            n = j - i;
                        }
                        path += "." + v[j + 1].text;
                    }
                }
                if (target) {
                    auto &owner = inputs.modules[target];
                    auto vis = m.visible.find(owner.name);
                    auto &named = v[i + n + 1];
                    if (vis == m.visible.end()) {
                        diag.report(D::err_module_hidden, t.site, {owner.name});
                        return;
                    }
                    if (!vis->second && !ctx.evaluating && !ctx.compiler_body && !ctx.operand) {
                        diag.report(D::err_phase_import, t.site, {owner.name, "program code"});
                        return;
                    }
                    if (target != m.id && owner.declarations.contains(named.text) &&
                        !owner.declarations.at(named.text)) {
                        diag.report(D::err_private_name, named.site, {named.text, owner.name});
                        return;
                    }
                    t.text = qualifier(owner.name);
                    out.push_back(t);
                    i += n;
                    continue;
                }
            }
            if (ctx.evaluating && ctx.local_at(v, i)) {
                if (ctx.integer_context == "[]")
                    diag.report(D::err_array_length, t.site, {t.text});
                else if (!ctx.integer_context.empty())
                    diag.report(D::err_phase_attribute, t.site,
                                {ctx.integer_context, "a compiler-known integer"});
                else
                    diag.report(D::err_preparation_value, t.site, {t.text});
                return;
            }
        }
        if (t == "$") {
            diag.report(D::err_phase_context, t.site, {"$", "expression"})
                .explain(
                    "a substitution belongs inside a code fragment such as meta::local { ... }");
            return;
        }
        if (t == "#" || t == "let1" || t == "for1" || t == "while1" || t == "if1") {
            unsupported(t);
            return;
        }
        out.push_back(std::move(t));
        ++i;
    }
}

void Session::prepare(View v, Context &ctx, Tokens &out) {
    if (ctx.depth > 160 && !v.empty()) {
        diag.report(D::err_nesting_limit, v[0].site, {"preparation", "160"});
        return;
    }
    while (!v.empty() && !diag.stopped()) {
        if (!step(v.front().site))
            return;
        auto end = next_item(v);
        auto seq = v.first(end);
        if (request.observe)
            stop(StageStop::Kind::Prepare, seq.front().site,
                 seq.front().origin ? seq.front().origin : ctx.origin);
        if (&out == &program_tokens && seq.front().position && shared(seq, ctx)) {
            v = v.subspan(end);
            continue;
        }
        if (&out == &program_tokens && ctx.module != current) {
            Tokens generated;
            item(seq, ctx, generated);
            if (!generated.empty())
                emit(generated, ctx.module);
        } else
            item(seq, ctx, out);
        if (&out == &program_tokens && !diag.stopped()) {
            workspace->sync();
            if (!publishing)
                publish_after();
        }
        v = v.subspan(end);
    }
}

void Session::initializer(View v, size_t head, Context ctx, Tokens &out) {
    auto eq = std::find(v.begin() + head + 2, v.end(), "=");
    if (eq == v.end()) {
        rewrite(v, ctx, out);
        return;
    }
    auto pattern = View(v.begin() + head + 2, eq);
    if (!family_pattern(pattern)) {
        ctx.destination = compact(pattern);
        if (ctx.destination == "auto")
            ctx.destination.clear();
        rewrite(v, ctx, out);
        return;
    }
    if (ctx.scope == Context::Scope::Structure) {
        diag.report(D::err_auto_field, v[head].site, {v[head].text});
        return;
    }
    if (eq + 1 == v.end() || v.back() != ";") {
        expected(v, eq - v.begin() + 1, "an initializer followed by ';'");
        return;
    }
    ctx.destination.clear();
    Tokens values;
    rewrite(View(eq + 1, v.end() - 1), ctx, values);
    if (diag.stopped())
        return;
    auto written = infer_pattern(pattern, values, ctx);
    if (diag.stopped())
        return;
    append(out, v.first(head + 2));
    append(out, written);
    out.push_back(*eq);
    append(out, values);
    out.push_back(v.back());
}

void Session::item(View v, Context &ctx, Tokens &out) {
    bool pub = v.front() == "pub";
    size_t start = pub ? 1 : 0;
    if (start == v.size()) {
        expected(v.front().site, "a declaration");
        return;
    }
    auto &t = v[start];
    auto &m = inputs.modules[ctx.module];
    if (ctx.builder && t == "return" && at(v, start + 1, "{")) {
        expected(v, start + 1, "a code fragment such as 'meta::local { ... }'");
        return;
    }
    if (ctx.builder && t == "return" && at(v, start + 2, "::") && at(v, start + 4, "{") &&
        !(at(v, start + 1, "meta") && at(v, start + 3, "local"))) {
        expected(v, at(v, start + 1, "meta") ? start + 3 : start + 1, "'meta::local'");
        return;
    }
    if (t == "struct1") {
        diag.report(D::err_phase_keyword, t.site, {t.text});
        return;
    }
    if (ctx.scope != Context::Scope::Block &&
        (t == "return" || t == "while" || t == "for" || t == "if" || t == "break" ||
         t == "continue" || t == "goto" || t == "switch")) {
        auto context = ctx.scope == Context::Scope::Module ? "module body" : "type body";
        auto &msg = diag.report(t.position ? D::err_insertion_context : D::err_phase_context,
                                t.site, {t.text, context});
        if (t.position)
            msg.note(D::note_insertion, t.position, {"fragment"});
        return;
    }
    if (t == "let1" && at(v, start + 1, "[")) {
        diag.report(D::err_compiler_binding, v[start + 1].site, {"an attribute", "let1"});
        return;
    }
    if (ctx.builder && v.back() == ";" &&
        (t == "return" || (t.kind == Kind::Name && at(v, 1, "=")))) {
        rewrite(v, ctx, out);
        return;
    }
    if (t == "label" && at(v, 2, ":") && v.size() > 3) {
        append(out, v.first(3));
        item(v.subspan(3), ctx, out);
        return;
    }
    if (t == "goto" || t == "break" || t == "continue") {
        append(out, v);
        return;
    }
    if (t == "else" && !ctx.arms) {
        expected(v, start, "a statement");
        return;
    }
    Tokens attributed;
    if ((t == "for" || t == "if" || t == "while" || t == "switch") && at(v, 1, "[")) {
        attributed = attributes(v, 1, ctx);
        if (diag.stopped())
            return;
        v = attributed;
    }
    if (t == "for") {
        for_loop(v, ctx, out);
        return;
    }
    if (t == "let1") {
        binding(v, ctx);
        return;
    }
    if (t == "if1" || t == "while1" || t == "for1") {
        control(v.subspan(start), ctx, out);
        return;
    }
    if (t == "module") {
        if (ctx.scope != Context::Scope::Module || v.size() != m.header.size() ||
            !std::equal(v.begin(), v.end(), m.header.begin(),
                        [](auto &a, auto &b) { return a.text == b.text; }))
            diag.report(D::err_namespace_owner, t.site, {spelling(v)});
        return;
    }
    if (t == "import" || t == "import1") {
        diag.report(D::err_late_import, t.site, {v.size() > start + 1 ? v[start + 1].text : ""});
        return;
    }
    if (t == "extern") {
        if (ctx.scope != Context::Scope::Module || ctx.depth || ctx.origin) {
            diag.report(D::err_generated_c, t.site);
            return;
        }
        if (v.size() != 3 || v[2].kind != Kind::CBlock) {
            expected(t.site, "a C block");
            return;
        }
        append(out, v);
        return;
    }
    if (t == "@" && v.back() == ";" && end_unary(v.subspan(1), ctx) == v.size() - 2) {
        if (at(v, 1, "drop_at") && at(v, 2, "(") && at(v, 3, "&") && v.size() >= 7) {
            size_t n;
            auto b = find(ctx, v.subspan(4), n);
            if (b && n + 6 == v.size() && !ctx.names.binding(b->name)) {
                diag.report(D::err_compiler_binding, t.site,
                            {"drop_at", "module-level let1 '" + b->name + "'"})
                    .note(D::note_declaration, b->site, {b->name});
                return;
            }
        }
        evaluate(v.subspan(1, v.size() - 2), ctx, "void", true);
        return;
    }
    if (!ctx.compiler_body && v.back() == ";" && t == "*" && v.size() > 3) {
        size_t n;
        auto ref = find(ctx, v.subspan(1), n);
        if (ref && n + 1 < v.size() && syntax::precedence(v[n + 1].text) == 1) {
            evaluate(v.first(v.size() - 1), ctx, {}, true);
            if (!diag.stopped())
                stop(StageStop::Kind::Assign, t.site);
            return;
        }
    }
    if (v.back() == ";" && t.kind == Kind::Name) {
        size_t n = 0;
        auto variable = find(ctx, v, n);
        auto target = n;
        while (variable && target < v.size()) {
            if (at(v, target, ".") && target + 1 < v.size())
                target += 2;
            else if (at(v, target, "["))
                target = matching(v, target) + 1;
            else
                break;
        }
        if (!ctx.compiler_body && variable && target < v.size() &&
            syntax::precedence(v[target].text) == 1) {
            if (!variable->writable) {
                diag.report(D::err_phase_assignment, t.site, {t.text});
                return;
            }
            if (variable->form == Binding::Form::Code && target == n && v[n] == "=") {
                auto code = fragment(v.subspan(n + 1, v.size() - n - 2), ctx);
                variable->tokens = std::move(code.tokens);
                variable->needs_block = code.needs_block;
            } else
                evaluate(v.first(v.size() - 1), ctx, {}, true);
            if (!diag.stopped())
                stop(StageStop::Kind::Assign, t.site);
            return;
        }
    }
    if (t == "#") {
        if (ctx.selecting_variable) {
            diag.report(D::err_generic_let_insertion, t.site);
            return;
        }
        insertion(v, ctx, out);
        return;
    }
    if (t == "specialize") {
        specialize_item(v, ctx, out);
        return;
    }
    size_t head = start + 1;
    if (at(v, head, "["))
        head = matching(v, head) + 1;
    if (at(v, head, "mut"))
        ++head;
    bool declaration =
        t == "fn" || t == "struct" || t == "enum" || t == "union" || t == "type" || t == "let";
    if (declaration || t == "impl" || t == "fn1") {
        if (head < v.size() &&
            (ctx.scope == Context::Scope::Module || ctx.scope == Context::Scope::Block) &&
            !ctx.concrete && !bind_name(ctx, v[head], false))
            return;
        if (define(v, ctx, head, out))
            return;
    }
    if (declaration && at(v, start + 1, "[")) {
        attributed = attributes(v, start + 1, ctx);
        if (diag.stopped())
            return;
        v = attributed;
        head = start + 1;
        if (at(v, head, "["))
            head = matching(v, head) + 1;
        if (at(v, head, "mut"))
            ++head;
    }
    if (declaration && head < v.size()) {
        auto &name = v[head];
        if (ctx.scope == Context::Scope::Module) {
            if (name == "std" || name == "meta") {
                diag.report(D::err_reserved_name, name.site,
                            {name.text, "a top-level declaration"});
                return;
            }
            m.declarations[name.text] = pub;
            using K = StageSymbol::Kind;
            declare(t == "fn" ? K::Function : t == "let" ? K::Global : K::Type, name);
        }
        if (at(v, head + 1, "<")) {
            unsupported(name, "generic declaration");
            return;
        }
    }
    if (t == "let" && at(v, head + 2, "meta") && at(v, head + 3, "::") && at(v, head + 4, "Name")) {
        name_local(v, ctx, out, head);
        return;
    }
    if (t == "fn") {
        procedure(v, ctx, out, head);
        return;
    }
    if (t == "struct" || t == "union" || t == "impl") {
        record(v, ctx, out, head);
        return;
    }
    if (t == "enum") {
        // Enumerators introduce names. They are never
        // value expressions, even when a compiler binding has that name.
        append(out, v);
        return;
    }
    Tokens prepared;
    if (t == "let" && head + 3 < v.size() && at(v, head + 1, ":")) {
        // Finish the initializer in the outer environment before a
        // declaration shadows a name that the initializer itself reads.
        initializer(v, head, ctx, prepared);
        if (ctx.scope == Context::Scope::Block && !diag.stopped())
            remember(prepared, ctx);
        append(out, prepared);
        return;
    }

    // Prepare each block separately. A runtime branch retains both arms.
    bool arms = std::exchange(ctx.arms, t == "switch");
    size_t i = 0;
    while (i < v.size() && !diag.stopped()) {
        auto brace = std::find(v.begin() + i, v.end(), "{") - v.begin();
        rewrite(v.subspan(i, brace - i), ctx, prepared);
        if (size_t(brace) == v.size() || diag.stopped())
            break;
        auto end = matching(v, brace);
        if (end == v.size()) {
            unclosed("body", v[brace].site, v, brace);
            return;
        }
        block(v.subspan(brace, end - brace + 1), ctx, prepared);
        i = end + 1;
    }
    ctx.arms = arms;
    append(out, prepared);
}
} // namespace huc::stage

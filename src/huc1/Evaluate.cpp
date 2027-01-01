#include "huc/common/Numbers.h"
#include "huc1/Session.h"
#include "huc1/Workspace.h"
#include <algorithm>

namespace huc::stage {
std::string value_text(const Binding &b) {
    if (b.enumerators) {
        auto it = b.enumerators->find(b.value.bits());
        return it == b.enumerators->end() ? std::string() : it->second;
    }
    if (b.bytes)
        return quote(*b.bytes);
    if (b.form != Binding::Form::Value)
        return spelling(b.tokens);
    if (b.type == "bool")
        return b.value.truth() ? "true" : "false";
    if (b.type == "c8")
        return quote(std::string(1, static_cast<char>(b.value.bits())), '\'');
    auto ptr = b.value.address();
    if (ptr.kind == interp::Pointer::Kind::String)
        return quote(ptr.text);
    if (ptr.kind == interp::Pointer::Kind::Function)
        return qualifier(ptr.text);
    if (ptr.kind == interp::Pointer::Kind::Object)
        return "<compiler object>";
    if (b.type.ends_with("*") || b.type.starts_with("fn("))
        return "null";
    if (b.value.bytes.empty() || b.value.bytes.size() > 8)
        return b.type;
    return TargetNumber{
        b.value.bits(),
        {unsigned(b.value.bytes.size() * 8), b.type.starts_with('i'), b.type.starts_with('f')}}
        .str();
}

std::string literal(const Binding &b) {
    if (b.bytes)
        return quote(*b.bytes);
    auto &t = b.type;
    if (t == "c8") {
        constexpr char digits[] = "0123456789abcdef";
        auto byte = b.value.bits() & 255;
        return std::string("'\\x") + digits[byte >> 4] + digits[byte & 15] + "'";
    }
    if (t == "bool" || b.enumerators)
        return value_text(b);
    if (t == "f32" || t == "f64") {
        auto digits = value_text(b);
        if (digits.find_first_not_of("-+0123456789eE.") != std::string::npos ||
            (b.value.bits() && !(b.value.bits() << 1)))
            return "bit_as<" + t + ">(" + std::to_string(b.value.bits()) + "u" + t.substr(1) + ")";
        if (digits.find_first_of(".eE") == std::string::npos)
            digits += ".0";
        return digits + t;
    }
    if (t == "usize" || t == "isize" || t == "i8" || t == "i16" || t == "i32" || t == "i64" ||
        t == "u8" || t == "u16" || t == "u32" || t == "u64")
        return value_text(b) + t;
    auto ptr = b.value.address();
    if (ptr.kind == interp::Pointer::Kind::String && !ptr.offset && t == "c8*")
        return quote(ptr.text);
    if (ptr.kind == interp::Pointer::Kind::Function)
        return qualifier(ptr.text);
    if ((t.ends_with('*') || t.starts_with("fn(") || t.starts_with("fn [")) && !b.value.truth())
        return "as<" + t + ">(null)";
    return {};
}

// Evaluate with a private checked body. The checker determines the result
// type once and the interpreter executes final MIR, including all calls.
// Names of compiler storage are mapped to explicit ports. Program globals
// cannot acquire a compiler location by having the same spelling.
Binding Session::evaluate(View expression, Context &caller, std::string type, bool statement,
                          bool retain, View pattern) {
    if (expression.empty() || diag.stopped()) {
        if (!diag.stopped())
            expected({}, "a compiler expression");
        return {};
    }
    Evaluation chain(*this);
    ++evaluations;
    auto site = span(expression);
    if (!step(site))
        return {};
    Context ctx = caller;
    ctx.evaluating = true;
    std::map<std::string, Bound> ports;
    ctx.ports = &ports;
    // An entire island inside another compiler expression already has
    // its destination. Do not ask an aggregate to spell a runtime literal.
    if (!statement && expression.size() > 1 && expression.front() == "@" &&
        end_unary(expression.subspan(1), ctx) + 1 == expression.size())
        expression = expression.subspan(1);
    Tokens tokens;
    rewrite(expression, ctx, tokens);
    if (!diag.stopped() && !pattern.empty())
        type = compact(infer_pattern(pattern, tokens, ctx));
    if (diag.stopped())
        return {};
    Text text;
    workspace->sync();
    if (diag.stopped())
        return {};
    auto &p = workspace->program;
    std::map<front::SymbolId, Bound> vars = compiler_storage;
    for (auto &[name, v] : ports) {
        auto id = workspace->port(ctx.module, name, *v);
        if (!id || diag.stopped())
            return {};
        vars[id] = v;
    }
    text.append("() -> void {", site, ctx.origin);
    if (!statement)
        text.append(" let __huc_result: " + (type.empty() ? "auto" : type) + " =", site,
                    ctx.origin);
    text.append(tokens);
    text.append("; }", site, ctx.origin);
    auto entry = workspace->expression(std::move(text), ctx, site);
    if (!entry || diag.stopped())
        return {};
    front::SymbolId capture;
    auto &wrapper = p.definition(entry);
    auto &stmt = p.tree.statements[p.tree.statements[wrapper.body].statements.front()];
    Binding result;
    result.site = site;
    if (!statement) {
        capture = p.bindings.at(stmt.binding.index);
        auto t = p.symbols[capture].type;
        result.type = type_name(p, t);
        result.identity = t;
        if (p.types[t].kind == front::Kind::Enum) {
            auto &names = enum_names[t];
            if (!names) {
                names = std::make_shared<std::map<uint64_t, std::string>>();
                for (auto [bits, sym] : p.types[t].enumerators)
                    (*names)[bits] = result.type + "::" + p.symbols[sym].name;
            }
            result.enumerators = names;
        }
    } else if (stmt.expr) {
        auto t = p.expr(stmt.expr).type;
        if (t != front::void_type && t != front::never_type && !type.empty()) {
            diag.report(D::err_phase_item, site, {p.types[t].name});
            return {};
        }
    }
    auto answer = execute(entry, caller, vars, capture, retain);
    result.storage = std::move(answer.retained);
    result.value = std::move(answer.value);
    if (evaluating == 1 && !diag.stopped() && !heap.empty())
        check_heap(site, retain ? &result.value : nullptr);
    return result;
}

interp::Result Session::execute(front::SymbolId entry, Context &caller,
                                const std::map<front::SymbolId, Bound> &vars,
                                front::SymbolId capture, bool retain, bool builder) {
    auto &p = workspace->program;
    interp::Request eval{.function = entry,
                         .cancellation = request.cancellation,
                         .max_steps = request.limits.instructions,
                         .max_bytes = request.limits.storage_bytes,
                         .execution = &execution,
                         .active_entry = builder,
                         .wrapper = !builder};
    eval.retain = retain;
    eval.capture = capture;
    eval.intrinsic = [&](front::SymbolId id) -> const interp::Intrinsic * {
        auto it = operations.find(id);
        return it != operations.end() ? &it->second : nullptr;
    };
    eval.returning = [&](front::SymbolId id) {
        if (auto node = cleanups.extract(id); node)
            cleanup(node.mapped().first, node.mapped().second);
    };
    eval.prepare = [&](front::SymbolId id, Span site) { return prepare_call(id, site); };
    eval.storage = [&](front::SymbolId id) -> std::shared_ptr<interp::Object> {
        auto it = compiler_storage.find(id);
        if (it == compiler_storage.end())
            return {};
        auto &v = *it->second;
        if (!v.storage)
            v.storage =
                std::make_shared<interp::Object>(interp::Object{v.value, v.writable, true, v.site});
        return v.storage;
    };
    for (auto &[id, v] : vars) {
        if (!v->storage)
            v->storage = std::make_shared<interp::Object>(
                interp::Object{v->value, v->writable, true, v->site});
        eval.globals[id] = v->storage;
    }
    auto update = [&] {
        for (auto &[n, v] : globals)
            if (v->storage)
                v->value = v->storage->value;
        for (auto &[n, v] : caller.locals)
            if (v->storage)
                v->value = v->storage->value;
        for (auto &[id, v] : vars) {
            v->value = eval.globals.at(id)->value;
            for (auto &frame : frames)
                for (auto &local : frame.variables)
                    if (local.object == v->object && v->object)
                        local = inspect(*v, local.name);
        }
    };
    auto depth = frames.size();
    auto builder_bindings = builder ? frames.back().variables.size() : 0;
    if (request.observe)
        eval.observe = [&](const interp::Stop &event) {
            update();
            if (!event.function || (event.function == eval.function && !builder))
                return;
            auto &sym = p.symbols[event.function];
            auto point = workspace->location(event.site);
            auto at = point.source;
            using K = interp::Stop::Kind;
            if (builder && event.function == entry) {
                if (event.kind == K::Enter || event.kind == K::Leave)
                    return;
            } else if (event.kind == K::Enter) {
                enter(CompilerFrame::Kind::Evaluation,
                      display_names.contains(sym.name) ? display_names.at(sym.name) : sym.qualified,
                      at, workspace->location(sym.span).source, point.origin,
                      arguments_of[event.function]);
            } else if (event.kind == K::Leave) {
                stop(StageStop::Kind::Return, at);
                leave(at);
            } else if (frames.size() <= depth)
                return;
            if (event.kind != K::Enter && event.kind != K::Leave && !frames.empty()) {
                auto &locals = frames.back().variables;
                auto count = (builder && event.function == entry)
                                 ? builder_bindings
                                 : arguments_of[event.function].size();
                locals.resize(count);
                for (auto &var : event.variables) {
                    auto &name = p.symbols[var.symbol];
                    if (!name.tracked())
                        continue;
                    auto snapshot = inspect(var.symbol, var.value);
                    if (var.caller && var.caller < frames.size()) {
                        auto &outer = frames[frames.size() - 1 - var.caller];
                        for (auto &old : outer.variables)
                            if (old.name == snapshot.name &&
                                old.declaration == snapshot.declaration)
                                old = snapshot;
                    } else if (!var.caller)
                        locals.push_back(std::move(snapshot));
                }
                stop(event.kind == K::Write   ? StageStop::Kind::Assign
                     : event.kind == K::Error ? StageStop::Kind::Error
                                              : StageStop::Kind::Statement,
                     at, point.origin);
            }
        };
    Diagnostics errors;
    auto answer = interp::run(p, workspace->mir, eval, errors);
    frames.resize(depth);
    if (errors.stopped() && !diag.stopped()) {
        workspace->report(errors);
        return {};
    }
    update();
    return answer;
}

void Session::binding(View v, Context &ctx) {
    bool pub = v[0] == "pub";
    auto i = pub ? 2u : 1u;
    bool mut = at(v, i, "mut");
    i += mut;
    if (i >= v.size() || v[i].kind != Kind::Name || !at(v, i + 1, ":") || v.back() != ";") {
        expected(span(v), "a let1 declaration");
        return;
    }
    auto &name = v[i];
    if (!bind_name(ctx, name, true))
        return;
    auto body = v.subspan(i + 2, v.size() - i - 3);
    auto init = std::find(body.begin(), body.end(), "=");
    if (init == body.begin() || init == body.end() || init + 1 == body.end()) {
        expected(name.site, "a compiler initializer");
        return;
    }
    auto &m = inputs.modules[ctx.module];
    bool global = ctx.scope == Context::Scope::Module && !ctx.temporary;
    auto key = global ? m.name + "::" + name.text : name.text;
    auto &bindings = global ? globals : ctx.locals;
    Tokens written;
    auto type_context = ctx;
    type_context.evaluating = true;
    auto pattern = body.first(init - body.begin());
    auto initializer = body.subspan(init - body.begin() + 1);
    Bound b;
    if (family_pattern(pattern))
        b = std::make_shared<Binding>(evaluate(initializer, ctx, {}, false, true, pattern));
    else {
        rewrite(pattern, type_context, written);
        b = std::make_shared<Binding>(compiler_value(initializer, ctx, compact(written)));
    }
    if (diag.stopped())
        return;
    b->site = name.site;
    b->name = name.text;
    b->id = declare(StageSymbol::Kind::CompilerVariable, name, b->type);
    b->writable = mut;
    b->temporary = ctx.temporary;
    b->object = ++next_object;
    if (b->storage)
        b->storage->writable = mut;
    if (!global && b->form == Binding::Form::Value) {
        if (ctx.on_return && !ctx.temporary)
            ctx.on_return->push_back(b);
        else
            ctx.owned.push_back(b);
    }
    bindings[key] = b;
    if (!global)
        roots.emplace(b->object, b);
    ctx.runtime.erase(name.text);
    ctx.local_sites.erase(name.text);
    ctx.mutable_names.erase(name.text);
    if (global) {
        m.declarations[name.text] = pub;
        m.compiler_names[name.text] = name.site;
    } else if (request.observe && !frames.empty())
        frames.back().variables.push_back(inspect(*b));
    stop(StageStop::Kind::Bind, name.site);
}

void Session::control(View v, Context &ctx, Tokens &out) {
    Evaluation chain(*this);
    if (!at(v, 1, "(")) {
        expected(v, 1, "'('");
        return;
    }
    auto close = matching(v, 1);
    if (!at(v, close + 1, "{")) {
        expected(v, close + 1, "a braced compiler body");
        return;
    }
    auto end = matching(v, close + 1);
    if (end == v.size()) {
        diag.report(D::err_deferred_delimiter, v[close + 1].site, {"block"});
        return;
    }
    auto header = v.subspan(2, close - 2);
    auto body = v.subspan(close + 2, end - close - 2);
    auto test = [&](View condition, Context &scope) {
        auto answer = evaluate(condition, scope);
        if (!diag.stopped() && answer.type != "bool")
            diag.report(D::err_phase_condition, span(condition), {v[0].text});
        return !diag.stopped() && answer.value.truth();
    };
    if (v[0] == "if1") {
        if (test(header, ctx))
            prepare(body, ctx, out);
        else if (!diag.stopped() && end + 1 < v.size()) {
            auto rest = v.subspan(end + 2);
            if (at(rest, 0, "if1"))
                control(rest, ctx, out);
            else if (at(rest, 0, "{") && rest.back() == "}")
                prepare(rest.subspan(1, rest.size() - 2), ctx, out);
            else
                expected(v, end + 2, "a block or 'if1'");
        }
        return;
    }
    Context loop = ctx;
    loop.current_scope.clear();
    loop.temporary = true;
    std::vector<View> updates;
    auto saved = frames.back().variables.size();
    if (v[0] == "for1") {
        auto clauses = split(header, false, ";");
        if (clauses.size() != 3) {
            diag.report(D::err_for_header, v[0].site);
            return;
        }
        if (!clauses[0].empty()) {
            if (clauses[0].front() == "let") {
                expected(clauses[0], 0, "'let1' in a compiler loop");
                return;
            }
            if (clauses[0].front() == "let1")
                binding(header.first(clauses[0].size() + 1), loop);
            else
                evaluate(clauses[0], loop, {}, true);
        }
        header = clauses[1];
        updates = expressions(clauses[2], loop);
    }
    for (unsigned n = 0; !diag.stopped() && (header.empty() || test(header, loop)); ++n) {
        if (!step(v[0].site))
            break;
        auto iteration = loop;
        // A deferred body can already carry the request's origin. Add
        // the loop round above each distinct chain, including insertions.
        std::map<OriginId, OriginId> rounds;
        auto round = [&](OriginId parent) {
            auto &id = rounds[parent ? parent : ctx.origin];
            if (!id)
                id = sources.origins.add({v[0].site,
                                          parent ? parent : ctx.origin,
                                          v[0].text + " iteration " + std::to_string(n),
                                          {},
                                          n});
            return id;
        };
        iteration.origin = round(ctx.origin);
        Tokens words(body.begin(), body.end());
        for (auto &word : words)
            word.origin = round(word.origin);
        auto local_count = frames.back().variables.size();
        prepare(words, iteration, out);
        cleanup(iteration.module, iteration.owned, loop.owned.size());
        frames.back().variables.resize(local_count);
        for (auto update : updates)
            if (!diag.stopped())
                evaluate(update, loop, {}, true);
        if (!diag.stopped())
            stop(StageStop::Kind::Assign, v[0].site);
    }
    cleanup(loop.module, loop.owned, ctx.owned.size());
    frames.back().variables.resize(saved);
}
} // namespace huc::stage

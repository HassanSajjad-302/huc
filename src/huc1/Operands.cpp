#include "huc/common/Numbers.h"
#include "huc1/Session.h"
#include "huc1/Workspace.h"
#include <algorithm>

namespace huc::stage {
namespace {
bool unsized(View v) {
    if (v.size() == 2 && v[0] == "-")
        v = v.subspan(1);
    return v.size() == 1 && (v[0].kind == Kind::Integer || v[0].kind == Kind::Float) &&
           syntax::parse_number(v[0].text).suffix.empty();
}
// The part of an expression that decides its type, if that part is made of
// literals only. Conditions and shift counts have types of their own, so a
// literal stands for a variable one.
Tokens typeless(View v) {
    auto join = [](Tokens left, View op, const Tokens &right) {
        if (left.empty() || right.empty())
            return Tokens{};
        append(left, op);
        append(left, right);
        return left;
    };
    auto group = [](const Token &site, const Tokens &inner) {
        if (inner.empty())
            return Tokens{};
        Tokens out{generated(site, "(")};
        append(out, inner);
        out.push_back(generated(site, ")"));
        return out;
    };
    if (v.empty())
        return {};
    if (v.size() == 1)
        return unsized(v) ? Tokens{v[0]} : Tokens{};
    // The operator that runs last splits the expression. Equal ones group to
    // the left, and ?: to the right.
    size_t split = v.size(), colon = v.size();
    int lowest = 100, shift = syntax::precedence("<<");
    for (size_t i = 0, open = 0; i < v.size(); ++i) {
        auto &t = v[i];
        if (t == "(" || t == "[") {
            i = matching(v, i);
            if (i >= v.size())
                return {};
            continue;
        }
        if (t == "?") {
            if (!open++ && colon == v.size())
                split = i;
            continue;
        }
        if (t == ":" && open) {
            if (!--open && colon == v.size())
                colon = i;
            continue;
        }
        bool prefix = !i || syntax::precedence(v[i - 1].text) || v[i - 1] == "~" ||
                      v[i - 1] == "!" || v[i - 1] == "old";
        auto level = prefix ? 0 : syntax::precedence(t.text);
        // Two angle brackets without a space are a shift.
        bool pair = (t == "<" || t == ">") && at(v, i + 1, t.text) && v[i + 1].adjacent;
        if (pair)
            level = shift;
        if (level && colon == v.size() && !open && level <= lowest) {
            lowest = level;
            split = i;
        }
        i += pair;
    }
    if (colon < v.size()) {
        auto yes = typeless(v.subspan(split + 1, colon - split - 1));
        auto arms = join(std::move(yes), v.subspan(colon, 1), typeless(v.subspan(colon + 1)));
        Tokens always{generated(v[0], "true", Kind::Keyword)};
        return group(v[0], join(std::move(always), v.subspan(split, 1), arms));
    }
    if (split < v.size()) {
        auto &op = v[split];
        auto left = typeless(v.first(split));
        if (lowest == shift) {
            auto count = typeless(v.subspan(split + 2));
            if (count.empty())
                count.push_back(generated(op, "0", Kind::Integer));
            return group(op, join(std::move(left), v.subspan(split, 2), count));
        }
        // Comparisons and logical operators give a bool.
        if (lowest < 5 || op == "==" || op == "!=" || op == "<" || op == "<=" || op == ">" ||
            op == ">=")
            return {};
        return group(op,
                     join(std::move(left), v.subspan(split, 1), typeless(v.subspan(split + 1))));
    }
    if (v[0] == "old")
        return typeless(v.subspan(1));
    if (v[0] == "-" || v[0] == "+" || v[0] == "~") {
        auto inner = typeless(v.subspan(1));
        if (!inner.empty())
            inner.insert(inner.begin(), v[0]);
        return inner;
    }
    return v[0] == "(" && matching(v, 0) + 1 == v.size() ? typeless(v.subspan(1, v.size() - 2))
                                                         : Tokens{};
}
// Such an expression can be ranked against any parameter, and takes the type
// that the other operands give: `yes ? 0.0 : 0.2` beside an f32. Empty for an
// expression with a type of its own.
Tokens untyped(View v) {
    bool literal = false, choice = false;
    for (size_t i = 0; i < v.size(); ++i) {
        literal |= unsized(v.subspan(i, 1));
        choice |= v[i] == "?";
    }
    return literal && (choice || v[0].kind != Kind::Name) ? typeless(v) : Tokens{};
}
} // namespace
// A type question is answered by the shared checker. Give it a private
// scope with the current concrete parameter types. Nothing runs and an
// inspected expression can never consume one of the caller's objects.
front::TypeId Session::probe(View words, Context &ctx, bool *writable) {
    if (words.empty() || diag.stopped())
        return {};
    Text text;
    workspace->sync();
    if (ctx.ports)
        for (auto &[n, b] : *ctx.ports)
            workspace->port(ctx.module, n, *b);
    auto site = span(words);
    text.append("(", site);
    bool first = true;
    std::string self = "__huc_self";
    std::set<std::string> used;
    for (size_t i = 0; i < words.size(); ++i) {
        auto &n = words[i].text;
        auto local = ctx.local_at(words, i);
        if (!local || !used.insert(n).second)
            continue;
        auto id = local_type(ctx, n, site);
        auto t = id ? workspace->spell(ctx.module, id, site) : local->written;
        if (t.empty() || t.find("auto") != t.npos)
            continue;
        auto name = n == "self" ? self : n;
        auto source = local->site ? local->site : site;
        if (!first)
            text.append(",", source);
        first = false;
        std::string access = local->writable ? "mut " : "";
        if (id && workspace->program.types[id].abstract) {
            // Nobody can pass an abstract structure. Its methods borrow it,
            // and so does this function.
            text.append(name + ": " + access + t + "*", source);
            self = "(*" + name + ")";
        } else
            text.append(access + name + ": " + t, source);
    }
    text.append(") -> void { let [noinit] mut __huc_type: type_of(", site);
    // A sole call operand may begin with old. The operand of type_of
    // needs its own grouping since it is no longer in the call.
    bool old = words.front() == "old";
    if (old)
        text.append("(", site);
    for (auto &token : words) {
        auto t = token == "self" ? token.spell(self) : token;
        text.append(View(&t, 1));
    }
    if (old)
        text.append(")", site);
    text.append("); }", site);
    auto id = workspace->expression(std::move(text), ctx, site, true);
    if (!id || diag.stopped())
        return {};
    auto &p = workspace->program;
    auto &decl = p.definition(id);
    auto &last = p.tree.statements[p.tree.statements[decl.body].statements.back()];
    if (writable)
        *writable = p.expr(p.tree.types[p.tree.decls[last.binding].type].queried).writable;
    return p.symbols[p.bindings.at(last.binding.index)].type;
}

front::TypeId Session::local_type(Context &ctx, const std::string &name, Span site) {
    auto local = ctx.names.runtime(name);
    if (!local)
        return {};
    if (local->identity)
        return local->identity;
    if (local->written.empty() || local->written.find("auto") != std::string::npos)
        return {};
    local->identity = workspace->resolve(ctx.module, local->written, site);
    return local->identity;
}

// Keep the checked identity across operand capture, deduction and type_of.
// A printable name belongs to a particular destination module. On request
// also tell whether the operand is a place that the program may write.
front::TypeId Session::infer(View v, Context &ctx, bool *writable) {
    using front::bool_type;
    using front::Builtin;
    using front::char_type;
    using front::i32_type;
    while (v.size() > 2 && v.front() == "(" && matching(v, 0) + 1 == v.size())
        v = v.subspan(1, v.size() - 2);
    if (v.empty() || diag.stopped())
        return {};
    auto &first = v.front();
    auto &p = workspace->program;
    auto &m = inputs.modules[ctx.module];
    auto key = m.name + "::" + first.text;
    if (v.size() == 1) {
        if (first == "true" || first == "false")
            return bool_type;
        if (first == "null")
            return {};
        if (first.kind == Kind::String)
            return p.types.pointer(char_type, false);
        if (first.kind == Kind::Character)
            return char_type;
        if (auto local = ctx.names.runtime(first.text)) {
            if (writable)
                *writable = local->writable;
            return local_type(ctx, first.text, first.site);
        }
        if (auto bound = ctx.names.binding(first.text)) {
            auto &b = *bound;
            if (b.identity)
                return b.identity;
            return workspace->resolve(ctx.module, b.type, first.site);
        }
        if (ctx.ports)
            if (auto it = ctx.ports->find(first.text); it != ctx.ports->end())
                return it->second->identity;
        if (auto group = groups.find(key); group != groups.end()) {
            auto &defs = group->second.definitions;
            if (defs.size() != 1 || defs.front().generic)
                return {};
        }
        if (auto it = instances.find(first.text); it != instances.end() && it->second.variable)
            return workspace->resolve(ctx.module, it->second.result, first.site);
    }
    if ((v.size() == 1 || (v.size() == 2 && first == "-")) &&
        (v.back().kind == Kind::Integer || v.back().kind == Kind::Float)) {
        auto n = syntax::parse_number(v.back().text);
        if (n.valid) {
            if (!n.suffix.empty())
                return p.types.named(n.suffix);
            if (n.floating)
                return front::builtin(Builtin::F64);
            auto x = Integer(n.digits, n.base);
            if (v.size() == 2)
                x = x.negate();
            if (x.fits(32, true))
                return i32_type;
            if (x.fits(64, true))
                return front::builtin(Builtin::I64);
            if (x.fits(64, false))
                return front::builtin(Builtin::U64);
        }
    }
    if (v.size() == 2 && first == "&" && ctx.names.runtime(v[1].text)) {
        auto id = local_type(ctx, v[1].text, v[1].site);
        if (id)
            return p.types.pointer(id, ctx.names.runtime(v[1].text)->writable);
    }
    return probe(v, ctx, writable);
}

void Session::remember(View v, Context &ctx) {
    if (v.empty() || v[0] != "let" || v.back() != ";")
        return;
    size_t i = 1;
    if (at(v, i, "["))
        i = matching(v, i) + 1;
    bool mut = at(v, i, "mut");
    i += mut;
    if (i >= v.size() || !at(v, i + 1, ":"))
        return;
    auto &name = v[i];
    auto start = i + 2;
    auto it = std::find(v.begin() + start, v.end(), "=");
    auto type =
        compact(v.subspan(start, (it == v.end() ? v.size() - 1 : size_t(it - v.begin())) - start));
    front::TypeId id;
    if (type == "auto" && it != v.end() && it + 1 < v.end() - 1) {
        id = infer(View(it + 1, v.end() - 1), ctx);
    } else if (at(v, start, "type_of") && at(v, start + 1, "(")) {
        auto end = matching(v, start + 1);
        if (end == size_t(it - v.begin()) - 1 && end < v.size())
            id = infer(v.subspan(start + 2, end - start - 2), ctx);
    }
    if (id)
        type = workspace->spell(ctx.module, id, name.site);
    ctx.names.declare(name.text, {canonical(type), id, name.site, mut});
}

std::string Session::type(View v, Context &ctx) {
    if (v.size() >= 4 && v[0] == "type_of" && at(v, 1, "(") && matching(v, 1) == v.size() - 1) {
        Tokens words;
        auto local = ctx;
        local.evaluating = false;
        local.type_query = true;
        rewrite(v.subspan(2, v.size() - 3), local, words);
        auto id = infer(words, local);
        return workspace->spell(ctx.module, id, span(v));
    }
    Tokens out;
    rewrite(v, ctx, out);
    // Resolve aliases through the checked declarations. Replaying an
    // alias's source would reintroduce unprepared generic arguments.
    return canonical(compact(out));
}

Binding Session::argument(View v, Context &ctx, std::string expected) {
    if (v.empty()) {
        this->expected({}, "an angle argument");
        return {};
    }
    if (v.size() == 1) {
        if (v[0].substitution)
            return substitutions[v[0].substitution];
        size_t count;
        if (auto bound = find(ctx, v, count);
            bound && (expected.empty() || expected == "auto" || bound->form == Binding::Form::Type))
            return *bound;
    }
    // A type can begin with parentheses, as in (mut T*)*.
    auto head = v;
    while (head.size() > 1 && head[0] == "(")
        head = head.subspan(1);
    auto &first = head.front();
    if (at(v, 0, "meta") && at(v, 1, "::") && v.size() > 2) {
        diag.report(D::err_builder_storage, first.site,
                    {"meta::" + v[2].text, "an angle argument"});
        return {};
    }
    auto ref = reference(ctx, head);
    bool auto_kind = expected.empty() || expected == "auto";
    auto group = groups.find(ref.key);
    auto &p = workspace->program;
    bool value = first != "c" && at(head, ref.offset + 1, "::");
    if (group != groups.end() && !group->second.definitions.empty() &&
        group->second.definitions.front().kind != "struct")
        value = true;
    if (first == "c" && at(head, 1, "::") && head.size() > 2)
        value = !workspace->foreign_type(ctx, head[2]);
    if (auto it = p.registry.find(ref.key);
        it != p.registry.end() && !p.symbols[it->second].is_type())
        value = true;
    if (auto_kind && !value &&
        (first.kind == Kind::Builtin || first == "type_of" || first == "mut" || first == "fn" ||
         (first.kind == Kind::Name && !at(head, ref.offset + 1, "(") &&
          (v.back() == "*" || v.back() == "]" || v.back() == ">" ||
           inputs.modules[ref.module].declarations.contains(head[ref.offset].text) ||
           at(head, 1, "::") || instances.contains(first.text))))) {
        auto t = type(v, ctx);
        Binding value{Binding::Form::Type};
        value.site = span(v);
        value.identity = workspace->resolve(ctx.module, t, value.site);
        value.type = value.identity ? workspace->spell(ctx.module, value.identity, value.site) : t;
        return value;
    }
    auto value_context = ctx;
    value_context.destination = auto_kind ? "" : expected;
    auto result = evaluate(v, value_context, value_context.destination);
    if (!diag.stopped() &&
        ((result.identity && workspace->program.types[result.identity].pointer()) ||
         result.type == "meta::Code"))
        diag.report(D::err_binder, result.site,
                    {spelling(v), "the value contains a pointer or compiler handle"});
    return result;
}

// The type that a binder gives to a value, or 'auto'.
std::string Session::binder_type(const Parameter &binder, Context &ctx) {
    auto declared =
        View(binder.type.begin(), std::find(binder.type.begin(), binder.type.end(), "="));
    auto text = compact(declared);
    return text == "auto" || text == "meta::Args" ? "auto" : type(declared, ctx);
}

std::vector<Binding> Session::arguments(View v, Context &ctx, const Definition &def) {
    std::vector<Binding> out;
    Context hints{def.module};
    hints.names = LocalScope(def.enclosing);
    for (auto entry : split(v, true)) {
        if (diag.stopped())
            break;
        if (!entry.empty()) {
            size_t n = 0;
            if (auto b = find(ctx, entry, n);
                b && b->form == Binding::Form::List && n == entry.size()) {
                out.insert(out.end(), b->entries.begin(), b->entries.end());
                continue;
            }
        }
        std::string hint;
        if (out.size() < def.binders.size())
            hint = binder_type(def.binders[out.size()], hints);
        out.push_back(argument(entry, ctx, hint));
        if (out.size() <= def.binders.size()) {
            auto b = std::make_shared<Binding>(out.back());
            b->binder = true;
            hints.names.bind(def.binders[out.size() - 1].name.text, std::move(b));
        }
    }
    return out;
}

std::vector<Operand> Session::operands(View v, Context &ctx, const Definition *builder,
                                       bool delayed) {
    std::vector<Operand> out;
    for (auto part : expressions(v, ctx)) {
        if (part.empty()) {
            expected(span(v), "an argument");
            break;
        }
        if (part.size() == 1) {
            size_t n;
            if (auto binding = find(ctx, part, n);
                binding && binding->form == Binding::Form::List) {
                for (auto &item : binding->entries) {
                    if (item.tokens.empty()) {
                        diag.report(D::err_list_use, part[0].site, {part[0].text, "a value list"});
                        break;
                    }
                    out.push_back({item.tokens, item.type, false, {}, {}, item.identity});
                }
                continue;
            }
        }
        auto &a = out.emplace_back();
        if (builder) {
            auto local = part.size() == 1 ? ctx.names.runtime(part[0].text) : nullptr;
            if (delayed && (part.front() == "#" || at(part, 2, "local") ||
                            (local && local->written == "meta::Code"))) {
                append(a.words, part);
                a.type = "meta::Code";
                a.code_input = true;
                continue;
            }
            if (at(part, 0, "(") && matching(part, 0) + 1 == part.size()) {
                auto inner = part;
                while (inner.size() >= 3 && inner[0] == "(" &&
                       matching(inner, 0) + 1 == inner.size())
                    inner = inner.subspan(1, inner.size() - 2);
                size_t n;
                if (auto value = find(ctx, inner, n);
                    value && n == inner.size() && value->form == Binding::Form::Capture)
                    part = inner;
            }
            size_t size;
            auto source = find(ctx, part, size);
            if (source && source->form == Binding::Form::List && at(part, size, "[") &&
                matching(part, size) + 1 == part.size()) {
                source = std::make_shared<Binding>(
                    select(*source, part.subspan(size + 1, part.size() - size - 2), ctx));
                size = part.size();
            }
            if (source && size == part.size() &&
                (source->form == Binding::Form::Capture || source->form == Binding::Form::Name ||
                 source->form == Binding::Form::Code || source->form == Binding::Form::Block)) {
                a.supplied = source;
                a.words = source->tokens;
                a.type = source->type;
                a.identity = source->identity;
                continue;
            }
            auto &params = builder->parameters;
            size_t slot =
                out.size() - 1 + (!params.empty() && compact(params.front().type) == "meta::Block");
            if (slot < params.size() && compact(params[slot].type) == "meta::Name" &&
                part.front() != ".") {
                auto reason =
                    part.size() == 1 && part.front().kind == Kind::Name
                        ? "a name literal needs the leading dot in '." + part.front().text + "'"
                        : "this parameter needs a name literal";
                diag.report(D::err_builder_name, span(part), {reason})
                    .note(D::note_source, params[slot].name.site);
                break;
            }
            if (part.front() == "#" || at(part, 2, "local")) {
                a.supplied = std::make_shared<Binding>(fragment(part, ctx));
                a.words = a.supplied->tokens;
                a.type = a.supplied->type;
                continue;
            }
        }
        if (part.front() == "." || part.front() == "#" || at(part, 2, "local")) {
            append(a.words, part);
            a.type = part.front() == "." ? "meta::Name" : "meta::Code";
            continue;
        }
        auto sub = ctx;
        sub.destination.clear();
        sub.capturing = true;
        sub.capture_values = delayed;
        if (builder) {
            sub.compiler_body = false;
            sub.ports = nullptr;
            sub.evaluating = false;
            sub.operand = true;
        }
        rewrite(part, sub, a.words);
        if (diag.stopped())
            break;
        if (builder)
            for (size_t i = 0; i < a.words.size(); ++i) {
                auto &t = a.words[i];
                if (i &&
                    (a.words[i - 1] == "." || a.words[i - 1] == "->" || a.words[i - 1] == "::"))
                    continue;
                if (auto local = ctx.local_at(a.words, i))
                    t.bound = local->site;
            }
        a.literal = unsized(a.words);
        if (!builder)
            a.untyped = untyped(a.words);
        a.identity = infer(a.words, ctx);
        if (a.identity)
            a.type = workspace->spell(ctx.module, a.identity, span(a.words));
    }
    return out;
}
} // namespace huc::stage

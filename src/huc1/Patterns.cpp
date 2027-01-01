#include "huc1/Workspace.h"
#include <algorithm>

namespace huc::stage {
namespace {
// A pattern can name a type through an alias, a C typedef or the local
// name of a module, and can give a value as an expression. Settle it once,
// where it is written. Afterwards only binders are names, and an alias is
// written with the parts of its type. So two patterns for the same type
// have the same words, and a request matches by identity.
class Settler {
    Session &session;
    const Definition &spec;
    Context scope;
    Context file; // C names belong to the file and not to the family's module.
    Tokens out;

    bool binder(View v) const {
        return v.size() == 1 && std::any_of(spec.binders.begin(), spec.binders.end(),
                                            [&](auto &b) { return b.name == v[0].text; });
    }
    void word(const Token &from, std::string text) {
        out.push_back(generated(from, std::move(text), Kind::Builtin));
    }
    void word(const Token &from, std::string text, Binding b) {
        word(from, std::move(text));
        out.back().substitution = session.substitutions.add(std::move(b));
    }
    void family(const Token &from, const std::string &key) {
        Binding b{Binding::Form::Family};
        b.type = key;
        word(from, qualifier(key), std::move(b));
    }
    // A value has the type of its binder or one of its own ("auto"). If
    // only the request knows the type (""), compare the text.
    void value(const Token &from, const Binding &b, const std::string &expected) {
        auto text = expected == "auto" && b.value_key.empty() ? literal(b) : value_word(b);
        if (expected.empty())
            word(from, std::move(text));
        else
            word(from, std::move(text), b);
    }
    // The element of a pointer or array.
    template <class Write> void element(const Token &from, Write write) {
        auto start = out.size();
        write();
        if (out.size() > start + 1 &&
            (out[start] == "fn" || out.back() == "*" || out.back() == "]")) {
            out.insert(out.begin() + start, generated(from, "("));
            word(from, ")");
        }
    }
    void type(const Token &from, front::TypeId id) {
        auto &t = session.workspace->program.types[id];
        auto instance = session.instances.find(t.name);
        if (t.pointer() || t.kind == front::Kind::Array) {
            if (t.writable)
                word(from, "mut");
            element(from, [&] { type(from, t.element); });
            if (t.pointer())
                return word(from, "*");
            word(from, "[");
            word(from, std::to_string(t.count));
            word(from, "]");
        } else if (t.callable() && t.signature.calling == front::Convention::Native) {
            word(from, "fn");
            word(from, "(");
            for (size_t i = 0; i < t.signature.parameters.size(); ++i) {
                if (i)
                    word(from, ",");
                type(from, t.signature.parameters[i]);
            }
            word(from, ")");
            word(from, "->");
            type(from, t.signature.result);
        } else if (t.declaration && instance != session.instances.end()) {
            auto &made = instance->second;
            auto &binders = session.groups.at(made.family).definitions.front().binders;
            family(from, made.family);
            word(from, "<");
            for (size_t i = 0; i < made.arguments.size(); ++i) {
                auto &b = made.arguments[i];
                if (i)
                    word(from, ",");
                if (b.form == Binding::Form::Type)
                    type(from, b.identity);
                else
                    value(from, b, i < binders.size() ? compact(binders[i].type) : "auto");
            }
            word(from, ">");
        } else {
            Binding b{Binding::Form::Type};
            b.type = session.workspace->spelling(id);
            b.identity = id;
            word(from, b.type, b);
        }
    }
    void concrete(View v, const std::string &expected) {
        auto b = session.argument(v, v[0] == "c" ? file : scope, expected);
        if (session.diag.stopped())
            return;
        auto from = v[0];
        from.site = span(v);
        if (b.form == Binding::Form::Type && b.identity)
            type(from, b.identity);
        else if (b.form != Binding::Form::Value)
            session.expected(from.site, "a type or value");
        else if (session.value_argument(b, spec.name.text, from.site))
            value(from, b, expected);
    }
    void entry(View v, const std::string &expected) {
        if (session.diag.stopped())
            return;
        if (v.empty()) {
            session.expected(spec.name.site, "a type or value");
            return;
        }
        if (binder(v))
            return append(out, v);
        size_t last = v.size() - 1;
        if (v[0] == "(" && matching(v, 0) == last)
            return entry(v.subspan(1, last - 1), expected);
        if (!expected.empty() && expected != "auto")
            return concrete(v, expected);
        if (v[0] == "fn") {
            auto end = matching(v, 1);
            if (!at(v, 1, "(") || !at(v, end + 1, "->"))
                return concrete(v, expected);
            append(out, v.first(2));
            list(v.subspan(2, end - 2), nullptr);
            append(out, v.subspan(end, 2));
            return entry(v.subspan(end + 2), "auto");
        }
        if (v.back() == "*") {
            size_t head = v[0] == "mut";
            append(out, v.first(head));
            element(v[0], [&] { entry(v.subspan(head, last - head), "auto"); });
            return out.push_back(v[last]);
        }
        size_t i = 0;
        if (v.back() == "]")
            while (i < last && (v[i] != "[" || matching(v, i) != last))
                ++i;
        if (v.back() == ">")
            while (i < last && v[i] != "<")
                ++i;
        if (!i || i == last)
            return concrete(v, expected);
        if (v.back() == "]") {
            auto start = out.size();
            element(v[0], [&] { entry(v.first(i), "auto"); });
            if (session.diag.stopped())
                return;
            auto id = out.back().substitution;
            if (!id || session.substitutions[id].form != Binding::Form::Value) {
                auto count = v.subspan(i + 1, last - i - 1);
                out.push_back(v[i]);
                out.push_back(binder(count) ? count[0] : session.integer_argument(count, scope));
                return out.push_back(v[last]);
            }
            out.resize(start); // An element of a table and not an array type.
        } else {
            const Definition *primary = nullptr;
            if (binder(v.first(i)))
                append(out, v.first(i));
            else {
                auto ref = session.reference(scope, v);
                auto found = session.groups.find(ref.key);
                if (found == session.groups.end() || found->second.definitions.empty()) {
                    session.diag.report(D::err_unknown_name, v[ref.offset].site,
                                        {v[ref.offset].text});
                    return;
                }
                primary = &found->second.definitions.front();
                if (!session.visible(*primary, scope, v[ref.offset]))
                    return;
                if (primary->kind != "struct")
                    return concrete(v, expected);
                family(v[0], ref.key);
            }
            out.push_back(v[i]);
            list(v.subspan(i + 1, last - i - 1), primary);
            return out.push_back(v[last]);
        }
        concrete(v, expected);
    }

  public:
    Settler(Session &session, const Definition &spec, const Context &ctx)
        : session(session), spec(spec), scope(ctx), file{ctx.source()} {
        scope.evaluating = file.evaluating = true;
        file.definition = spec.position;
    }
    void list(View v, const Definition *primary) {
        Context hints{primary ? primary->module : scope.module};
        auto parts = split(v, true);
        if (primary) {
            hints.names = LocalScope(primary->enclosing);
            auto variadic = [](auto &binders, const Token *name) {
                return std::any_of(binders.begin(), binders.end(), [&](auto &b) {
                    return compact(b.type) == "meta::Args" && (!name || b.name == name->text);
                });
            };
            // A list takes any number, and a list binder gives any number.
            bool many = variadic(primary->binders, nullptr);
            bool rest = !parts.empty() && binder(parts.back()) &&
                        variadic(spec.binders, &parts.back().front());
            size_t given = parts.size() - rest, needed = primary->binders.size() - many;
            if ((given < needed && (many || !rest)) || (given > needed && !many)) {
                session.diag.report(D::err_specialization_header,
                                    v.empty() ? spec.name.site : span(v),
                                    {spec.name.text, "'" + primary->name.text + "' takes " +
                                                         (many ? "at least " : "") +
                                                         std::to_string(needed) + " entries"});
                return;
            }
        }
        std::set<std::string> open;
        size_t i = 0;
        for (auto part : parts) {
            if (i)
                word(spec.name, ",");
            auto *b = primary && i < primary->binders.size() ? &primary->binders[i] : nullptr;
            ++i;
            std::string expected = primary ? "auto" : "";
            if (b)
                expected = std::any_of(b->type.begin(), b->type.end(),
                                       [&](auto &word) { return open.contains(word.text); })
                               ? ""
                               : session.binder_type(*b, hints);
            auto start = out.size();
            entry(part, expected);
            if (session.diag.stopped())
                return;
            if (!b)
                continue;
            if (auto id = out[start].substitution; id && out.size() == start + 1)
                hints.names.bind(b->name.text,
                                 std::make_shared<Binding>(session.substitutions[id]));
            else
                open.insert(b->name.text);
        }
    }
    Tokens take() { return std::move(out); }
};

// A variable of the narrower pattern stands for a distinct unknown.
// Matching the wider pattern against these terms proves inclusion without
// guessing a bound on list lengths or enumerating concrete types.
struct Term {
    std::string op;
    std::vector<Term> parts;
    bool variable() const { return op.starts_with('$'); }
    bool tail() const { return op == "..."; }
    bool operator==(const Term &) const = default;
};

struct Pattern {
    const Definition &def;
    std::string prefix;
    Term sequence(View v, unsigned depth) const {
        Term r{"sequence"};
        for (auto item : split(v, true))
            r.parts.push_back(parse(item, depth + 1));
        return r;
    }
    Term parse(View v, unsigned depth) const {
        if (depth >= 192 || v.empty())
            return {"invalid"};
        if (v.size() == 1) {
            for (auto &b : def.binders)
                if (v[0] == b.name.text)
                    return {compact(b.type) == "meta::Args" ? "..." : "$" + prefix + b.name.text};
        }
        if (v[0] == "(" && matching(v, 0) + 1 == v.size())
            return parse(v.subspan(1, v.size() - 2), depth + 1);
        if (at(v, 0, "fn") && at(v, 1, "(")) {
            auto end = matching(v, 1);
            if (at(v, end + 1, "->"))
                return {
                    "fn",
                    {sequence(v.subspan(2, end - 2), depth), parse(v.subspan(end + 2), depth + 1)}};
        }
        if (v.back() == "*") {
            bool write = at(v, 0, "mut");
            if (v.size() <= 1 + size_t(write))
                return {"invalid"};
            return {write ? "mut*" : "*",
                    {parse(v.subspan(write, v.size() - 1 - write), depth + 1)}};
        }
        if (v.back() == "]" && v.size() >= 4 && at(v, v.size() - 3, "[")) {
            return {"array",
                    {parse(v.first(v.size() - 3), depth + 1),
                     parse(v.subspan(v.size() - 2, 1), depth + 1)}};
        }
        if (v.back() == ">") {
            auto begin = std::find(v.begin(), v.end(), "<");
            if (begin != v.end())
                return {"application",
                        {parse(View(v.begin(), begin), depth + 1),
                         sequence(View(begin + 1, v.end() - 1), depth)}};
        }
        return {canonical(compact(v))};
    }
    Term root() const { return sequence(def.angles, 0); }
};

struct Unifier {
    std::map<std::string, Term> substitutions;
    bool both = false;
    Term reduce(const Term &t) const {
        if (t.variable()) {
            if (auto i = substitutions.find(t.op); i != substitutions.end())
                return reduce(i->second);
        }
        Term r{t.op};
        for (auto &c : t.parts)
            r.parts.push_back(reduce(c));
        return r;
    }
    static bool contains(const Term &term, const std::string &v) {
        if (term.op == v)
            return true;
        return std::any_of(term.parts.begin(), term.parts.end(),
                           [&](auto &t) { return contains(t, v); });
    }
    std::optional<Term> combine(const Term &a, const Term &b) {
        auto x = reduce(a), y = reduce(b);
        if (x == y)
            return x;
        // For containment the variables in the second pattern are rigid.
        if (x.variable() && (both || x.op.starts_with("$A"))) {
            if (contains(y, x.op) || y.tail())
                return {};
            substitutions[x.op] = y;
            return y;
        }
        if (both && y.variable())
            return combine(y, x);
        if (x.op != y.op)
            return {};
        Term result{x.op};
        auto &l = x.parts, &r = y.parts;
        for (size_t i = 0; i < l.size() || i < r.size(); ++i) {
            if (i < l.size() && l[i].tail()) {
                result.parts.insert(result.parts.end(), r.begin() + i, r.end());
                break;
            }
            if (both && i < r.size() && r[i].tail()) {
                result.parts.insert(result.parts.end(), l.begin() + i, l.end());
                break;
            }
            if (i >= l.size() || i >= r.size())
                return {};
            auto next = combine(l[i], r[i]);
            if (!next)
                return {};
            result.parts.push_back(std::move(*next));
        }
        return result;
    }
};
std::string describe(const Term &t) {
    if (t.op == "...")
        return "Rest";
    if (t.variable())
        return "T" + t.op.substr(1);
    if (t.op == "*" || t.op == "mut*")
        return (t.op == "mut*" ? "mut " : "") + describe(t.parts[0]) + "*";
    if (t.op == "array")
        return describe(t.parts[0]) + "[" + describe(t.parts[1]) + "]";
    if (t.op == "application")
        return describe(t.parts[0]) + "<" + describe(t.parts[1]) + ">";
    if (t.op == "fn")
        return "fn(" + describe(t.parts[0]) + ") -> " + describe(t.parts[1]);
    if (t.op != "sequence")
        return t.op + (t.parts.empty() ? "" : "<" + describe(t.parts[0]) + ">");
    std::string out;
    for (auto &part : t.parts) {
        if (!out.empty())
            out += ", ";
        out += describe(part);
    }
    return out;
}

bool includes(const Term &wide, const Term &narrow) {
    return Unifier{}.combine(wide, narrow).has_value();
}
// Give every distinct variable a canonical position for equality of
// intersection patterns, independent of the source names of their binders.
Term normalize(Term t) {
    std::map<std::string, unsigned> ids;
    auto rename = [&](auto &&self, Term &n) -> void {
        if (n.variable())
            n.op = "$" + std::to_string(ids.try_emplace(n.op, ids.size()).first->second);
        for (auto &c : n.parts)
            self(self, c);
    };
    rename(rename, t);
    return t;
}
} // namespace

void Session::settle_pattern(Definition &spec, const Definition &primary, const Context &ctx) {
    Settler settler(*this, spec, ctx);
    settler.list(spec.angles, &primary);
    if (!diag.stopped())
        spec.angles = settler.take();
}

bool narrower(const Definition &a, const Definition &b) {
    if (!b.pattern)
        return a.pattern;
    if (!a.pattern)
        return false;
    return includes(Pattern{b, "A"}.root(), Pattern{a, "B"}.root()) &&
           !includes(Pattern{a, "A"}.root(), Pattern{b, "B"}.root());
}

void Session::check_patterns(ModuleId current) {
    for (auto &[name, g] : groups) {
        if (g.definitions.empty() || !g.definitions.front().generic)
            continue;
        auto &primary = g.definitions.front();
        if (primary.forward && primary.author == current && primary.owner.empty()) {
            diag.report(D::err_family_forward, primary.name.site,
                        {primary.name.text, "the file has no definition"});
            return;
        }
        for (auto &right : g.definitions) {
            if (!right.pattern || right.author != current)
                continue;
            for (auto &left : g.definitions) {
                if (!left.pattern || left.order >= right.order)
                    continue;
                if (narrower(left, right) || narrower(right, left))
                    continue;
                auto a = Pattern{left, "A"}.root(), b = Pattern{right, "B"}.root();
                Unifier u;
                u.both = true;
                auto intersection = u.combine(a, b);
                if (!intersection)
                    continue;
                auto overlap = normalize(u.reduce(*intersection));
                if (normalize(a) != normalize(b) &&
                    std::any_of(g.definitions.begin(), g.definitions.end(), [&](auto &c) {
                        return c.pattern && normalize(Pattern{c, "C"}.root()) == overlap;
                    }))
                    continue;
                diag.report(D::err_specialization_overlap, right.name.site,
                            {right.name.text, "<" + describe(overlap) + ">"})
                    .note(D::note_candidate, left.name.site, {compact(left.angles), "overlaps"})
                    .note(D::note_candidate, right.name.site, {compact(right.angles), "overlaps"});
                return;
            }
        }
    }
}
} // namespace huc::stage

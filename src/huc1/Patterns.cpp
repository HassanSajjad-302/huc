#include "huc1/Session.h"
#include <algorithm>

namespace huc::stage {
namespace {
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

#include "huc1/Workspace.h"
#include <algorithm>

namespace huc::stage {
bool at(View v, size_t i, std::string_view name) {
    return i < v.size() && v[i] == name;
}
Span span(View v) {
    return v.empty() ? Span{} : v.front().site.through(v.back().site);
}
Token generated(const Token &from, std::string word, Kind kind) {
    return {std::move(word), from.site, from.origin, kind};
}
void append(Tokens &out, View v) {
    out.insert(out.end(), v.begin(), v.end());
}
std::string qualifier(std::string_view module) {
    std::string out;
    for (char c : module)
        if (c == '.')
            out += "::";
        else
            out += c;
    return out;
}
std::string spelling(View v) {
    std::string out;
    for (size_t i = 0; i < v.size(); ++i) {
        auto &t = v[i];
        if (i && !t.adjacent)
            out += ' ';
        out += t.text;
    }
    return out;
}
// The scanner only balances the outer delimiter. In particular, invalid
// parentheses inside an unselected braced body are of no interest here.
size_t matching(View v, size_t open) {
    if (open >= v.size())
        return v.size();
    auto &lhs = v[open].text;
    auto rhs = lhs == "(" ? ")" : lhs == "[" ? "]" : lhs == "{" ? "}" : ">";
    size_t depth = 1;
    for (size_t i = open + 1; i < v.size(); ++i) {
        if (lhs != "{" && v[i] == "{") {
            i = matching(v, i);
            if (i == v.size())
                return i;
        } else if (lhs == "<" && (v[i] == "(" || v[i] == "[")) {
            i = matching(v, i);
            if (i == v.size())
                return i;
        } else if (v[i] == lhs)
            ++depth;
        else if (v[i] == rhs && !--depth)
            return i;
    }
    return v.size();
}

namespace {
template <class Opens> std::vector<View> split_by(View v, Opens angle, std::string_view sep) {
    std::vector<View> out;
    size_t start = 0;
    for (size_t i = 0; i < v.size(); ++i) {
        if (v[i] == "(" || v[i] == "{" || v[i] == "[" || (v[i] == "<" && angle(i))) {
            auto end = matching(v, i);
            if (end < v.size())
                i = end;
        } else if (v[i] == sep) {
            out.push_back(v.subspan(start, i - start));
            start = i + 1;
        }
    }
    if (start < v.size() || sep == ";")
        out.push_back(v.subspan(start));
    return out;
}
} // namespace
std::vector<View> split(View v, bool angles, std::string_view sep) {
    return split_by(v, [&](size_t) { return angles; }, sep);
}
std::vector<View> Session::expressions(View v, const Context &ctx) const {
    return split_by(v, [&](size_t i) { return opens_angles(v, i, ctx); }, ",");
}
size_t next_item(View v) {
    // Only a condition or an arm goes on with an else, and a plain else ends it.
    // After a compiler loop or an insertion, an else is an arm of the switch around.
    bool open = !at(v, 0, "for1") && !at(v, 0, "while1") && !at(v, 0, "#");
    for (size_t i = 0; i < v.size(); ++i) {
        auto &t = v[i];
        if (t == ";" || t.kind == Kind::CBlock)
            return i + 1;
        if (t == "(" || t == "[") {
            i = matching(v, i);
            if (i == v.size())
                return i;
        } else if (t == "{") {
            bool literal =
                i >= 2 && v[i - 2] == "::" && v[i - 1] == "local" && !(i >= 4 && v[i - 4] == "#");
            i = matching(v, i);
            if (i == v.size())
                return i;
            if (literal)
                continue;
            if (open && at(v, i + 1, "else")) {
                open = at(v, i + 2, "if") || at(v, i + 2, "if1");
                continue;
            }
            if (at(v, i + 1, ";") && (at(v, 0, "struct") || at(v, 0, "enum") || at(v, 0, "union") ||
                                      at(v, 1, "struct") || at(v, 1, "enum") || at(v, 1, "union")))
                return i + 2;
            return i + 1;
        }
    }
    return v.size();
}

namespace {
size_t path_start(View v, size_t end) {
    size_t first = end - 1;
    while (first >= 2 && v[first - 1] == "::" && v[first - 2].kind == Kind::Name)
        first -= 2;
    return first;
}
size_t before_group(View v, size_t end, std::string_view open, std::string_view close) {
    unsigned depth = 1;
    for (auto i = end - 1; i;) {
        auto &t = v[--i];
        if (t == close)
            ++depth;
        if (t == open && !--depth)
            return i;
    }
    return 0;
}
} // namespace

// A deferred header already knows that it has an angle list. In an
// expression only the resolved left name can distinguish one from <.
bool Session::opens_angles(View v, size_t i, const Context &ctx) const {
    if (!i || !at(v, i, "<"))
        return false;
    if (i >= 3 && v[i - 3] == "c" && v[i - 2] == "::" && !access(v, i - 3))
        return false;
    auto &word = v[i - 1];
    if (word == "as" || word == "ptr_as" || word == "enum_as" || word == "bit_as" ||
        word == "size_of" || word == "align_of" || word == "offset_of" || word == "mut" ||
        (word.kind == Kind::Phase && word.text.starts_with("is_")))
        return true;
    if (word.kind != Kind::Name)
        return false;
    auto first = path_start(v, i);
    if (first && (v[first - 1] == "." || v[first - 1] == "->")) {
        if (!method_names.contains(word.text) || !at(v, matching(v, i) + 1, "("))
            return false;
        // A field can share a name with a family on a different type.
        // A known receiver lets us settle that case without a probe.
        if (first >= 2) {
            if (auto object = ctx.names.runtime(v[first - 2].text)) {
                auto &p = workspace->program;
                auto id = object->identity;
                if (!id) {
                    auto found =
                        p.registry.find(inputs.modules[ctx.module].name + "::" + object->written);
                    if (found != p.registry.end())
                        id = p.symbols[found->second].type;
                }
                if (id && p.types[id].pointer())
                    id = p.types[id].element;
                if (id)
                    if (auto sym = p.member(id, word.text);
                        sym && p.symbols[sym].kind == front::SymbolKind::Field)
                        return false;
            }
        }
        return true;
    }
    // Behind a type stands a method, and nobody compares one.
    if (i > 2 && v[i - 2] == "::" && method_names.contains(word.text) &&
        ends_type(v.first(i - 2), ctx))
        return true;
    if (first && v[first - 1] == "#")
        return true;
    if (v[first] == "meta" && first + 1 < i)
        return true;
    if (first + 1 == i && (ctx.names.runtime(word.text) || ctx.names.binding(word.text)))
        return false;
    auto ref = reference(ctx, v.subspan(first, i - first));
    auto found = groups.find(ref.key);
    return found != groups.end() && !found->second.definitions.empty() &&
           found->second.definitions.front().generic;
}

// Tell an array type from an access to an element.
bool Session::array_suffix(View v, size_t i, const Context &ctx) const {
    return at(v, i, "[") && ends_type(v.first(i), ctx);
}

bool Session::ends_type(View v, const Context &ctx) const {
    auto i = v.size();
    while (i && v[i - 1] == "]")
        i = before_group(v, i, "[", "]");
    if (!i)
        return false;
    if (v[i - 1] == "*")
        return true;
    if (v[i - 1] == ")") {
        auto open = before_group(v, i, "(", ")");
        if (open && v[open - 1] == "type_of")
            return true;
        // Behind a name or a value the parentheses hold arguments.
        if (open && (v[open - 1].kind == Kind::Name || v[open - 1] == ">" || v[open - 1] == ")" ||
                     v[open - 1] == "]"))
            return false;
        return ends_type(v.first(i - 1).subspan(open + 1), ctx);
    }
    if (v[i - 1] == ">")
        i = before_group(v, i, "<", ">");
    if (!i)
        return false;
    auto &word = v[i - 1];
    if (word.kind == Kind::Builtin || word == "auto")
        return true;
    if (word.kind != Kind::Name)
        return false;
    auto start = path_start(v, i);
    if (access(v, start))
        return false;
    if (start + 1 == i) {
        if (ctx.names.runtime(word.text))
            return false;
        if (auto b = ctx.names.binding(word.text))
            return b->form == Binding::Form::Type;
    }
    if (v[start] == "c" && start + 1 < i)
        return workspace->foreign_type(ctx, word);
    auto ref = reference(ctx, v.subspan(start, i - start));
    if (auto g = groups.find(ref.key); g != groups.end() && !g->second.definitions.empty())
        return g->second.definitions.front().kind == "struct";
    auto &p = workspace->program;
    auto sym = p.registry.find(ref.key);
    return sym != p.registry.end() && p.symbols[sym->second].is_type();
}

bool access(View v, size_t i) {
    if (!i)
        return false;
    if (!at(v, i - 1, "->"))
        return at(v, i - 1, ".") || at(v, i - 1, "::");
    // In fn(A) -> B the result begins a type. A call followed by ->,
    // on the other hand, selects a member.
    if (i < 3 || v[i - 2] != ")")
        return true;
    size_t depth = 1;
    for (size_t j = i - 2; j;) {
        auto &word = v[--j];
        if (word == ")")
            ++depth;
        if (word == "(" && !--depth) {
            if (j && v[j - 1] == "]") {
                auto n = j - 1;
                while (n && v[n] != "[")
                    --n;
                j = n;
            }
            return !j || v[j - 1] != "fn";
        }
    }
    return true;
}

size_t Session::end_unary(View v, const Context &ctx) const {
    size_t i = 0;
    while (at(v, i, "+") || at(v, i, "-") || at(v, i, "~") || at(v, i, "!") || at(v, i, "&") ||
           at(v, i, "*") || at(v, i, "copy") || at(v, i, "take") || at(v, i, "@") || at(v, i, "#"))
        ++i;
    if (i >= v.size())
        return v.size();
    if (v[i].kind == Kind::String) {
        do
            ++i;
        while (i < v.size() && v[i].kind == Kind::String);
    } else if (v[i] != "(" && v[i] != "[")
        ++i;
    while (i < v.size()) {
        if (v[i] == "(" || v[i] == "[") {
            auto end = matching(v, i);
            if (end == v.size())
                return end;
            i = end + 1;
        } else if (v[i] == "<" && opens_angles(v, i, ctx)) {
            auto end = matching(v, i);
            if (end == v.size())
                break;
            i = end + 1;
        } else if (v[i] == "::" || v[i] == "." || v[i] == "->")
            i += 2;
        else
            break;
    }
    return std::min(i, v.size());
}
} // namespace huc::stage

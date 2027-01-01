#include "huc1/Workspace.h"
#include <algorithm>

namespace huc::stage {
// Attribute operands accept any integer type. An array bound has a usize
// destination, including for the unsuffixed literals within the expression.
Token Session::integer_argument(View words, Context &ctx, std::string attribute) {
    auto input = ctx;
    input.integer_context = attribute.empty() ? "[]" : attribute;
    auto value = evaluate(words, input, attribute.empty() ? "usize" : "");
    if (diag.stopped())
        return {};
    auto n = value.read().bits();
    auto &type = workspace->program.types[value.identity];
    if (attribute.empty()) {
        if (!n || value.identity != front::usize_type) {
            diag.report(D::err_array_length, span(words), {value_text(value)});
            return {};
        }
    } else if (type.kind != front::Kind::Integer || n > UINT32_MAX ||
               (type.is_signed && !value.read().bytes.empty() &&
                (value.read().bytes.back() & 128))) {
        diag.report(D::err_phase_attribute, span(words),
                    {attribute, "a nonnegative integer that fits in u32"});
        return {};
    }
    auto token = generated(words.front(), std::to_string(n), Kind::Integer);
    token.site = span(words);
    if (!token.origin)
        token.origin = ctx.origin;
    return token;
}

// Prepare one entry completely before touching its successor. Separators
// belong to the resulting list, so an empty insertion leaves none behind.
Tokens Session::attributes(View words, size_t open, Context &ctx) {
    auto close = matching(words, open);
    if (close >= words.size()) {
        expected(words[open].site, "']'");
        return {};
    }
    Tokens out;
    append(out, words.first(open));
    auto entry = [&](View part) {
        if (part.empty()) {
            diag.report(D::err_generated_attributes, words[open].site);
            return;
        }
        out.push_back(out.size() == open ? words[open] : generated(part[0], ","));
        if (part.size() > 3 && at(part, 1, "(") && part.back() == ")" &&
            (part[0] == "align" || part[0] == "pack" || part[0] == "bits" || part[0] == "unroll") &&
            (part.size() != 4 || part[2].kind != Kind::Integer)) {
            auto t = integer_argument(part.subspan(2, part.size() - 3), ctx, part[0].text);
            if (diag.stopped())
                return;
            append(out, part.first(2));
            out.push_back(std::move(t));
            out.push_back(part.back());
        } else
            append(out, part);
    };
    for (auto part : split(words.subspan(open + 1, close - open - 1), true)) {
        if (diag.stopped())
            return {};
        if (!at(part, 0, "#")) {
            entry(part);
            continue;
        }
        if (at(part, 1, "meta") && !at(part, 3, "local")) {
            diag.report(D::err_generated_attributes, part[0].site);
            return {};
        }
        auto code = fragment(at(part, 3, "local") ? part.subspan(1) : part, ctx);
        if (diag.stopped())
            return {};
        if (code.needs_block || std::any_of(code.tokens.begin(), code.tokens.end(), [](auto &t) {
                return t == ";" || t == "{" || t == "}" || t == "#" || t == "[" || t == "]";
            })) {
            diag.report(D::err_generated_attributes, part[0].site);
            return {};
        }
        Tokens expanded;
        expand_fragment(code, {}, ctx, expanded, part[0]);
        for (auto attr : split(expanded, true))
            entry(attr);
    }
    if (out.size() != open)
        out.push_back(words[close]);
    append(out, words.subspan(close + 1));
    return out;
}
} // namespace huc::stage

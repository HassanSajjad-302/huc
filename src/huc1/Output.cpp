#include "huc1/Output.h"
#include "huc/clang/Interop.h"
#include "llvm/Support/ConvertUTF.h"
#include <algorithm>
#include <sstream>

namespace huc::stage {
std::string quote(std::string_view bytes, char delimiter) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string out(1, delimiter);
    for (size_t i = 0; i < bytes.size(); ++i) {
        unsigned char ch = bytes[i];
        if (ch >= 128) {
            const auto *start = reinterpret_cast<const llvm::UTF8 *>(bytes.data() + i);
            if (llvm::isLegalUTF8Sequence(start, start + bytes.size() - i)) {
                auto count = llvm::getNumBytesForUTF8(ch);
                out += bytes.substr(i, count);
                i += count - 1;
                continue;
            }
        }
        if (ch == delimiter || ch == '\\') {
            out += '\\';
            out += ch;
        } else if (ch == '\n')
            out += "\\n";
        else if (ch == '\t')
            out += "\\t";
        else if (ch == '\r')
            out += "\\r";
        else if (ch < 32 || ch >= 127) {
            out += "\\x";
            out += digits[ch >> 4];
            out += digits[ch & 15];
        } else
            out += ch;
    }
    out += delimiter;
    return out;
}

bool identifier(std::string_view s) {
    auto letter = [](char c) {
        return c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
    };
    return !s.empty() && s != "_" && letter(s[0]) &&
           std::all_of(s.begin() + 1, s.end(),
                       [&](char c) { return letter(c) || (c >= '0' && c <= '9'); });
}

void Text::append(std::string_view part, Span site, OriginId origin) {
    if (part.empty())
        return;
    auto begin = static_cast<uint32_t>(bytes.size());
    bytes += part;
    if (site)
        ranges.push_back({begin, static_cast<uint32_t>(bytes.size()), site, origin});
}

void Text::append(View tokens, const Sources &sources) {
    // This intermediate text is for the parser. Keep angle adjacency
    // (which distinguishes shifts from separate tokens) across chunks.
    // Keep touching tokens together in messages if they are unchanged or renamed.
    // Substituting i32* in T=x or -1 in x-N must not form *= or --.
    Span before;
    for (auto &token : tokens) {
        if (token.text.empty() && token.expansion) {
            append(*token.expansion, sources);
            before = {};
            continue;
        }
        auto source = sources.text(token.site);
        bool same = source == token.text || (identifier(source) && identifier(token.text));
        auto written = same ? token.site : Span{};
        if (!bytes.empty()) {
            bool angle = (bytes.back() == '<' || bytes.back() == '>') &&
                         (token.text == "=" || token.text == "<" || token.text == ">");
            bool touching = before && before.file == written.file && before.end == written.begin;
            if (!touching && (!angle || !token.adjacent))
                bytes += ' ';
        }
        before = written;
        if (token.written_c)
            written_c.insert(bytes.size());
        if (token.materialized)
            materialized.insert(bytes.size());
        if (token.recipe)
            recipes.emplace(bytes.size(), token.recipe);
        if (!token.comment.empty())
            comments.emplace(bytes.size(), token.comment);
        append(token.text, token.site, token.origin);
    }
}

const PrintedRange *Text::lookup(uint32_t pos) const {
    auto it = std::lower_bound(ranges.begin(), ranges.end(), pos,
                               [](const auto &r, auto i) { return r.end <= i; });
    return it == ranges.end() || pos < it->begin ? nullptr : &*it;
}

PrintedRange Text::map(Span span) const {
    if (!span)
        return {};
    if (span.file != file)
        return {0, 0, span, {}};
    if (ranges.empty())
        return {};
    auto r = lookup(span.begin);
    if (!r) {
        auto it = std::lower_bound(ranges.begin(), ranges.end(), span.begin,
                                   [](auto &v, auto off) { return v.begin < off; });
        r = it == ranges.end() ? &ranges.back() : &*it;
    }
    PrintedRange result = *r;
    if (span.end > span.begin) {
        auto last = lookup(span.end - 1);
        if (last && last->origin == r->origin && last->source.file == r->source.file)
            result.source = r->source.through(last->source);
        if (r->end - r->begin == r->source.end - r->source.begin && span.begin >= r->begin &&
            span.end <= r->end) {
            result.source.begin += span.begin - r->begin;
            result.source.end = result.source.begin + span.end - span.begin;
        }
    }
    return result;
}

Diagnostic Text::remap(const Diagnostic &diagnostic, const Sources &sources) const {
    auto out = diagnostic;
    auto site = map(out.span);
    out.span = site.source;
    for (auto &n : out.notes)
        n.span = map(n.span).source;
    for (auto id : sources.trace(site.origin)) {
        auto &o = sources.origins[id];
        if (o.site == out.span)
            continue;
        out.note(D::note_source, o.site);
        out.notes.back().detail = o.description;
    }
    return out;
}

std::string Text::serialize(const Sources &sources, std::string_view module,
                            const Specializations &requests,
                            const Table<StageSymbolId, StageSymbol> &symbols) const {
    std::ostringstream out;
    auto span = [&](Span s) {
        out << "[" << s.file.index << "," << s.begin << "," << s.end << "]";
    };
    auto origin = [&](OriginId id) {
        if (id)
            out << id.index;
        else
            out << "null";
    };
    out << "{\"version\":1,\"module\":" << json_quote(module)
        << ",\"digest\":" << json_quote(foreign::Session::digest(bytes)) << ",\"files\":[";
    bool first = true;
    auto comma = [&] {
        if (!first)
            out << ',';
        first = false;
    };
    for (auto &f : sources.files()) {
        comma();
        out << "{\"name\":" << json_quote(f.logical_name)
            << ",\"digest\":" << json_quote(foreign::Session::digest(*f.buffer)) << "}";
    }
    out << "],\"origins\":[";
    first = true;
    uint32_t next = 0;
    for (auto &o : sources.origins) {
        OriginId id{next++};
        comma();
        out << "{\"site\":";
        span(o.site);
        out << ",\"parent\":";
        origin(o.parent);
        out << ",\"description\":" << json_quote(o.description);
        if (o.iteration)
            out << ",\"iteration\":" << *o.iteration;
        if (auto it = requests.find(id); it != requests.end()) {
            auto &info = it->second;
            out << ",\"specialization\":{\"name\":" << json_quote(info.name) << ",\"family\":";
            span(symbols[info.family].declaration);
            out << ",\"selected\":";
            auto &selected = symbols[info.selected];
            span(selected.definition ? selected.definition : selected.declaration);
            out << ",\"arguments\":[";
            bool more = false;
            for (auto &arg : info.arguments) {
                if (more)
                    out << ",";
                more = true;
                out << "{\"name\":" << json_quote(arg.name) << ",\"type\":" << json_quote(arg.type)
                    << ",\"value\":" << json_quote(arg.value) << "}";
            }
            out << "],\"permissions\":{";
            more = false;
            for (auto &[name, writable] : info.permissions) {
                if (more)
                    out << ",";
                more = true;
                out << json_quote(name) << ":" << (writable ? "true" : "false");
            }
            out << "}}";
        }
        if (!o.alternatives.empty()) {
            out << ",\"alternatives\":[";
            bool first = true;
            for (auto id : o.alternatives) {
                if (!first)
                    out << ",";
                origin(id);
                first = false;
            }
            out << "]";
        }
        out << "}";
    }
    out << "],\"ranges\":[";
    first = true;
    for (auto &r : ranges) {
        comma();
        out << "{\"begin\":" << r.begin << ",\"end\":" << r.end << ",\"source\":";
        span(r.source);
        out << ",\"origin\":";
        origin(r.origin);
        if (r.implicit)
            out << ",\"implicit\":true";
        out << "}";
    }
    out << "]}\n";
    return out.str();
}
} // namespace huc::stage

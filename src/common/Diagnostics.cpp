#include "huc/common/Diagnostics.h"
#include "llvm/Support/JSON.h"
#include <algorithm>
#include <sstream>

namespace huc {
namespace {
Diagnostic make_diagnostic(D id, Span where, std::vector<std::string> values) {
    auto &message = diag::lookup(id);
    if (values.size() != message.arguments.size())
        throw CompilerError("diagnostics",
                            "argument count for " + std::string(message.code) + " is " +
                                std::to_string(values.size()) + ", expected " +
                                std::to_string(message.arguments.size()),
                            where);
    Diagnostic result{id, where};
    for (size_t i = 0; i < values.size(); ++i)
        result.arguments.push_back({std::string(message.arguments[i]), std::move(values[i])});
    return result;
}
} // namespace

bool WarningOptions::enabled(D code) const {
    auto &msg = diag::lookup(code);
    using K = diag::Kind;
    if (msg.kind == K::Error || msg.kind == K::Note)
        return true;
    if (auto i = overrides.find(msg.code); i != overrides.end())
        return i->second;
    return msg.kind == K::DefaultWarning ||
           (msg.kind == K::RecommendedWarning ? recommended : optional);
}

bool Diagnostic::is_error() const {
    return promoted || diag::lookup(id).kind == diag::Kind::Error;
}
std::string_view Diagnostic::severity() const {
    if (is_error())
        return "error";
    return diag::lookup(id).kind == diag::Kind::Note ? "note" : "warning";
}

Diagnostic &Diagnostic::note(D code, Span where, std::vector<std::string> values) {
    if (diag::lookup(code).kind != diag::Kind::Note)
        throw CompilerError("diagnostics", "expected a note", where);
    notes.push_back(make_diagnostic(code, where, std::move(values)));
    return *this;
}

Diagnostic &Diagnostics::report(D id, Span where, std::vector<std::string> values) {
    auto entry = make_diagnostic(id, where, std::move(values));
    if (!options_.enabled(id) || errors_ >= 100) {
        suppressed_ = std::move(entry);
        return suppressed_;
    }
    if (!entry.is_error() && options_.as_errors)
        entry.promoted = true;
    if (entry.is_error())
        ++errors_;
    entries_.push_back(std::move(entry));
    return entries_.back();
}

std::string Diagnostic::message() const {
    auto text = diag::lookup(id).text;
    std::string result;
    while (!text.empty()) {
        auto start = text.find('{');
        if (start == std::string_view::npos) {
            result.append(text);
            break;
        }
        result.append(text.substr(0, start));
        auto end = text.find('}', start);
        auto key = text.substr(start + 1, end - start - 1);
        auto it = std::find_if(arguments.begin(), arguments.end(),
                               [&](const Argument &arg) { return arg.name == key; });
        if (end == std::string_view::npos || it == arguments.end())
            throw CompilerError("diagnostics", "invalid template", span);
        result += it->value;
        text.remove_prefix(end + 1);
    }
    if (!detail.empty())
        result += ": " + detail;
    return result;
}

void CompilerError::describe(const Sources &sources, std::string_view item, Span fallback) {
    auto location = [&](Span span) {
        if (!span || span.file.index >= sources.files().size())
            return std::string{};
        auto &file = sources[span.file];
        auto pos = file.locate(span.begin);
        return file.path.string() + ":" + std::to_string(pos.line) + ":" +
               std::to_string(pos.column);
    };
    auto place = where ? where : fallback;
    auto description = std::string(item);
    if (auto loc = location(place); !loc.empty())
        description += " at " + loc;
    if (!description.empty())
        context_.push_back(std::move(description));
    // Materialize the origin stack while the owning snapshot is alive.
    if (!place || place.file.index >= sources.files().size())
        return;
    auto origin = sources[place.file].origin;
    for (size_t depth = 0;
         origin && origin.index < sources.origins.size() && depth < sources.origins.size();
         ++depth) {
        auto &entry = sources.origins[origin];
        context_.push_back(entry.description + " at " + location(entry.site));
        origin = entry.parent;
    }
}
std::string CompilerError::report() const {
    std::string text = "internal compiler error in " + pass + ": " + what();
    for (auto &frame : context_)
        text += "\n  while processing " + frame;
    return text;
}

std::string json_quote(std::string_view s) {
    // A diagnostic for malformed source must itself remain valid UTF-8.
    if (!llvm::json::isUTF8(s))
        return json_quote(llvm::json::fixUTF8(s));
    static constexpr char hex[] = "0123456789abcdef";
    std::string r = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') {
            r += '\\';
            r += c;
        } else if (c < 32) {
            r += "\\u00";
            r += hex[c >> 4];
            r += hex[c & 15];
        } else
            r += c;
    }
    return r + '"';
}

std::string render(const Diagnostic &d, const Sources &sources, bool json) {
    auto &desc = diag::lookup(d.id);
    std::ostringstream out;
    auto span = d.span;
    std::string file;
    LineColumn loc;
    if (span) {
        const auto &f = sources[span.file];
        file = f.path.string();
        loc = f.locate(span.begin);
    }
    if (json) {
        out << "{\"code\":" << json_quote(desc.code) << ",\"severity\":" << json_quote(d.severity())
            << ",\"message\":" << json_quote(d.message()) << ",\"arguments\":{";
        const char *sep = "";
        for (auto &a : d.arguments) {
            out << sep << json_quote(a.name) << ':' << json_quote(a.value);
            sep = ",";
        }
        out << "},\"range\":";
        if (span)
            out << "{\"file\":" << json_quote(file) << ",\"begin\":" << span.begin
                << ",\"end\":" << span.end << ",\"line\":" << loc.line
                << ",\"column\":" << loc.column << '}';
        else
            out << "null";
        out << ",\"notes\":[";
        sep = "";
        for (auto &n : d.notes) {
            out << sep << render(n, sources, true);
            sep = ",";
        }
        out << "]}";
    } else {
        if (span)
            out << file << ':' << loc.line << ':' << loc.column << ": ";
        out << d.severity() << " [" << desc.code << "] " << d.message() << '\n';
        if (span) {
            auto line = sources[span.file].line(loc.line);
            auto prefix = line.substr(0, loc.column - 1);
            auto length = std::min<size_t>(line.size() - prefix.size(), span.end - span.begin);
            out << "    " << line << "\n    ";
            for (char c : prefix)
                out << (c == '\t' ? '\t' : ' ');
            out << '^' << std::string(length ? length - 1 : 0, '~') << '\n';
        }
        for (auto &note : d.notes)
            out << render(note, sources);
    }
    return out.str();
}
} // namespace huc

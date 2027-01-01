#include "huc/front/Syntax.h"
#include <algorithm>
#include <cctype>

namespace huc::syntax {
using K = TokenKind;
using namespace std::literals;
namespace {
constexpr auto words = std::to_array<std::string_view>(
    {"module", "pub",    "import",   "fn",      "type", "impl",  "struct", "let",
     "mut",    "self",   "this",     "extern",  "init", "copy",  "take",   "old",
     "drop",   "break",  "continue", "return",  "if",   "else",  "for",    "while",
     "as",     "ptr_as", "align_of", "size_of", "true", "false", "null",   "union",
     "enum",   "switch", "case",     "label",   "goto"});
constexpr auto builtins =
    std::to_array<std::string_view>({"i8", "i16", "i32", "i64", "isize", "u8", "u16", "u32", "u64",
                                     "usize", "c8", "bool", "f32", "f64", "void", "never"});
constexpr auto phase = std::to_array<std::string_view>(
    {"fn1", "let1", "if1", "for1", "while1", "import1", "specialize", "auto", "type_of", "is_basic",
     "is_relocatable", "is_copyable", "is_default_initializable"});
constexpr auto suffixes = std::to_array<std::string_view>(
    {"i8", "i16", "i32", "i64", "isize", "u8", "u16", "u32", "u64", "usize"});
constexpr bool alpha(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}
constexpr int digit(char c) {
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return 100;
}
template <class T> bool contains(const T &v, std::string_view s) {
    return std::find(v.begin(), v.end(), s) != v.end();
}
K classify(std::string_view w) {
    if (contains(words, w))
        return K::Keyword;
    if (contains(builtins, w))
        return K::Builtin;
    if (contains(phase, w))
        return K::Phase;
    return K::Name;
}

bool utf8(std::string_view s, uint32_t &bad) {
    for (size_t i = 0; i < s.size();) {
        bad = i;
        unsigned char first = s[i++];
        if (first < 128)
            continue;
        if (first < 0xc2 || first > 0xf4)
            return false;
        int n = first >= 0xf0 ? 3 : first >= 0xe0 ? 2 : 1;
        if (i + n > s.size())
            return false;
        unsigned char next = s[i];
        if ((first == 0xe0 && next < 0xa0) || (first == 0xed && next >= 0xa0) ||
            (first == 0xf0 && next < 0x90) || (first == 0xf4 && next >= 0x90))
            return false;
        while (n-- > 0)
            if ((s[i++] & 0xc0) != 0x80)
                return false;
    }
    return true;
}

class Lexer {
    File &file;
    std::string_view source;
    Diagnostics &diags;
    Language language;
    uint32_t pos = 0;
    char peek(unsigned offset = 0) const {
        return pos + offset < source.size() ? source[pos + offset] : '\0';
    }
    Span span(uint32_t begin) const { return {file.id, begin, pos}; }
    void emit(K kind, uint32_t start) {
        file.tokens.push_back({kind, span(start), source.substr(start, pos - start)});
    }
    void comment(bool c) {
        auto start = pos;
        bool block = peek(1) == '*';
        pos += 2;
        if (block) {
            while (pos < source.size() && !(peek() == '*' && peek(1) == '/'))
                ++pos;
            if (pos == source.size())
                diags.report(D::err_unterminated, span(start), {"block comment"});
            else
                pos += 2;
        } else {
            while (pos < source.size() && peek() != '\n') {
                if (c && peek() == '\\' && peek(1) == '\n')
                    ++pos;
                ++pos;
            }
        }
        if (!c)
            file.comments.push_back(span(start));
    }
    void quoted() {
        auto start = pos;
        char quote = source[pos++];
        while (pos < source.size() && peek() != '\n') {
            char ch = source[pos++];
            if (ch == quote)
                return;
            if (ch == '\\' && pos < source.size())
                ++pos;
        }
        diags.report(D::err_unterminated, span(start),
                     {quote == '"' ? "string literal" : "character literal"});
    }
    void c_block() {
        auto start = pos++;
        unsigned depth = 1;
        while (pos < source.size()) {
            auto ch = peek();
            if (ch == '/' && (peek(1) == '/' || peek(1) == '*')) {
                comment(true);
                continue;
            }
            if (ch == '\'' && pos > start && digit(source[pos - 1]) < 16 && digit(peek(1)) < 16) {
                ++pos;
                continue;
            }
            if (ch == '"' || ch == '\'') {
                quoted();
                continue;
            }
            ++pos;
            if (ch == '{')
                ++depth;
            if (ch == '}' && !--depth) {
                emit(K::CBlock, start);
                return;
            }
        }
        diags.report(D::err_unterminated, span(start), {"C block"});
        emit(K::Invalid, start);
    }
    void number() {
        auto start = pos;
        bool hex = peek() == '0' && (peek(1) == 'x' || peek(1) == 'X');
        while (pos < source.size()) {
            auto ch = peek();
            if (alpha(ch) || digit(ch) < 10) {
                ++pos;
                bool exp = hex ? (ch == 'p' || ch == 'P') : (ch == 'e' || ch == 'E');
                // A sign can follow an exponent marker only after a
                // significand. Keep the operator in e.g. 1usize+2.
                if (exp && (peek() == '+' || peek() == '-') && pos > start + 1 &&
                    (digit(source[pos - 2]) < (hex ? 16 : 10) || source[pos - 2] == '.'))
                    ++pos;
            } else if (ch == '.')
                ++pos;
            else
                break;
        }
        auto raw = source.substr(start, pos - start);
        auto parsed = parse_number(raw);
        // A deferred token may never be selected. Its spelling is checked
        // when the concrete preparation is lexed by the shared parser.
        if (!parsed.valid && language == Language::Huc0) {
            auto base = parsed.base == 16  ? "hexadecimal"
                        : parsed.base == 8 ? "octal"
                        : parsed.base == 2 ? "binary"
                                           : "decimal";
            if (parsed.bad_separator)
                diags.report(D::err_digit_separator, span(start), {base});
            else
                diags.report(D::err_invalid_number, span(start), {base, std::string(raw)});
        }
        emit(parsed.floating ? K::Float : K::Integer, start);
    }

  public:
    Lexer(File &f, const Sources &sources, Diagnostics &d, Language l)
        : file(f), source(*sources[f.id].buffer), diags(d), language(l) {}
    void run(std::stop_token cancel) {
        uint32_t bad = 0;
        if (!utf8(source, bad))
            diags.report(D::err_encoding, {file.id, bad, bad + 1}, {std::to_string(bad)});
        while (pos < source.size() && !diags.stopped()) {
            poll(cancel);
            auto start = pos;
            auto c = peek();
            if (std::isspace(static_cast<unsigned char>(c))) {
                ++pos;
                continue;
            }
            if (c == '/' && (peek(1) == '/' || peek(1) == '*')) {
                comment(false);
                continue;
            }
            if (c == '{' && file.tokens.size() >= 2 &&
                file.tokens[file.tokens.size() - 2].text == "extern" &&
                file.tokens.back().text == "\"C\"") {
                c_block();
                continue;
            }
            if (c == '"' || c == '\'') {
                quoted();
                emit(c == '"' ? K::String : K::Character, start);
                continue;
            }
            if (digit(c) < 10 || (c == '.' && digit(peek(1)) < 10)) {
                number();
                continue;
            }
            if (alpha(c)) {
                while (alpha(peek()) || digit(peek()) < 10)
                    ++pos;
                emit(classify(source.substr(start, pos - start)), start);
                continue;
            }
            ++pos;
            if ("()[]{}:@#,;.=<>+-*/%&|^!~?"sv.find(c) == std::string_view::npos) {
                if (language == Language::Huc1 && c == '$') {
                    emit(K::Punctuation, start);
                    continue;
                }
                if (language == Language::Huc0)
                    diags.report(D::err_token, span(start), {std::string(1, c)});
                emit(K::Invalid, start);
                continue;
            }
            auto pair = source.substr(start, 2);
            if (pair == "->" || pair == "::" || pair == "&&" || pair == "||" || pair == "++" ||
                pair == "--" || (peek() == '=' && "=!+-*/%&|^"sv.find(c) != std::string_view::npos))
                ++pos;
            emit(K::Punctuation, start);
        }
        emit(K::End, pos);
    }
};
} // namespace

int precedence(std::string_view s) {
#define HUC_OPERATOR(spelling, level)                                                              \
    if (s == spelling)                                                                             \
        return level;
#include "Lexemes.def"
#undef HUC_OPERATOR
    return 0;
}
bool Expr::comparison() const {
    auto level = precedence(op.text);
    return kind == Binary && (level == 8 || level == 9);
}
bool Expr::arithmetic() const {
    return kind == Binary && precedence(op.text) > 4 && !comparison();
}

Number parse_number(std::string_view raw) {
    Number n;
    auto text = raw;
    for (auto suffix : suffixes)
        if (text.ends_with(suffix)) {
            n.suffix = suffix;
            text.remove_suffix(suffix.size());
            break;
        }
    const bool hex = text.starts_with("0x") || text.starts_with("0X");
    auto e = text.find_first_of(hex ? "pP" : "eE");
    n.floating = e != text.npos || text.find('.') != text.npos;
    if (n.floating) {
        if (!n.suffix.empty())
            n.valid = false;
        if (text.ends_with("f32") || text.ends_with("f64")) {
            n.suffix = text.substr(text.size() - 3);
            text.remove_suffix(3);
        }
    }
    unsigned prefix = 0;
    if (hex) {
        n.base = 16;
        prefix = 2;
    } else if (text.starts_with("0o") || text.starts_with("0O")) {
        n.base = 8;
        prefix = 2;
    } else if (text.starts_with("0b") || text.starts_with("0B")) {
        n.base = 2;
        prefix = 2;
    } else if (!n.floating && text.size() > 1 && text.front() == '0')
        n.base = 8;
    bool dot = false, exponent = false, any = false, expdigit = false;
    for (size_t i = 0; i < text.size(); ++i) {
        char ch = text[i];
        if (i >= prefix) {
            auto base = exponent ? 10 : n.base;
            if (ch == '_') {
                if (i == prefix || i + 1 == text.size() || digit(text[i - 1]) >= base ||
                    digit(text[i + 1]) >= base)
                    n.bad_separator = true;
                continue;
            }
            if (digit(ch) < base) {
                if (exponent)
                    expdigit = true;
                else
                    any = true;
            } else if (ch == '.' && !dot && !exponent)
                dot = true;
            else if (i == e && any)
                exponent = true;
            else if ((ch != '+' && ch != '-') || !exponent || i != e + 1)
                n.valid = false;
        }
        if (n.floating || i >= prefix)
            n.digits += ch;
    }
    n.valid = n.valid && !n.bad_separator && any && (!exponent || expdigit) &&
              (!n.floating || n.base == 10 || (hex && exponent));
    return n;
}
std::optional<std::string> unescape(std::string_view s) {
    if (s.size() < 2 || s.front() != s.back())
        return {};
    std::string result;
    for (size_t i = 1; i + 1 < s.size(); ++i) {
        if (s[i] != '\\') {
            result += s[i];
            continue;
        }
        if (++i >= s.size() - 1)
            return {};
        switch (s[i]) {
        case 't':
            result += '\t';
            break;
        case 'n':
            result += '\n';
            break;
        case 'r':
            result += '\r';
            break;
        case 'a':
            result += '\a';
            break;
        case 'v':
            result += '\v';
            break;
        case 'b':
            result += '\b';
            break;
        case 'f':
            result += '\f';
            break;
        case '0':
            result += '\0';
            break;
        case '\\':
        case '"':
        case '\'':
            result += s[i];
            break;
        case 'x':
            if (i + 3 >= s.size() || digit(s[i + 1]) >= 16 || digit(s[i + 2]) >= 16)
                return {};
            result += static_cast<char>((digit(s[i + 1]) << 4) | digit(s[i + 2]));
            i += 2;
            break;
        default:
            return {};
        }
    }
    return result;
}
void lex(File &f, const Sources &s, Diagnostics &d, std::stop_token c, Language language) {
    Lexer(f, s, d, language).run(c);
}
std::string Path::str(std::string_view sep) const {
    std::string result;
    for (auto &part : parts) {
        if (!result.empty())
            result += sep;
        result += part.text;
    }
    return result;
}
} // namespace huc::syntax

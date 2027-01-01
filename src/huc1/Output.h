#pragma once
#include "huc/front/Program.h"
#include "huc/huc1/Compiler.h"
#include <map>
#include <set>

namespace huc::stage {
// A piece of source remains bound to its spelling through substitution,
// expansion, layout and rechecking. Origin chains live in Sources.
using SubstitutionId = Id<struct SubstitutionTag>;
struct Token {
    std::string text;
    Span site;
    OriginId origin;
    syntax::TokenKind kind = syntax::TokenKind::Punctuation;
    bool adjacent = false;
    std::string comment;
    bool materialized = false;
    SubstitutionId substitution;
    front::TypeId input; // Read a compiler binding at a nested builder call.
    bool written_c = false;
    uint32_t recipe = 0;    // Saved body, indexed by the checked header's name.
    Span position;          // Logical source_* position, separate from the spelling.
    Span bound;             // A captured local retains the particular binding at the call.
    front::SymbolId callee; // A captured call waits for the body that receives it.
    std::shared_ptr<const std::vector<Token>> expansion; // An unexpanded list or fragment.
    bool operator==(std::string_view s) const { return text == s; }
    // Keeps the path in front of the name.
    void rename(std::string_view name) {
        auto path = text.rfind("::");
        text.replace(path == text.npos ? 0 : path + 2, text.npos, name);
    }
    Token spell(std::string s) const {
        auto copy = *this;
        copy.text = std::move(s);
        return copy;
    }
};
using Tokens = std::vector<Token>;
using View = std::span<const Token>;

struct Text {
    FileId file{0}; // The root of a separate scratch or printed analysis.
    std::string bytes;
    std::vector<PrintedRange> ranges;
    // Comments anchored to declarations are emitted by the final printer.
    std::map<uint32_t, std::string> comments;
    std::map<uint32_t, uint32_t> recipes;
    std::set<uint32_t> materialized;
    std::set<uint32_t> written_c;
    Span array_count; // The destination of a compiler expression for a type suffix.
    void append(std::string_view, Span, OriginId = {});
    void append(View, const Sources &);
    const PrintedRange *lookup(uint32_t) const;
    PrintedRange map(Span) const;
    Diagnostic remap(const Diagnostic &, const Sources &) const;
    std::string serialize(const Sources &, std::string_view module, const Specializations &,
                          const Table<StageSymbolId, StageSymbol> &) const;
};

struct Emitter {
    const Huc1ExpandRequest &request;
    Diagnostics &diagnostics;
    Text &output;
    const Text &input;
    std::function<void(Span)> printed;
    std::map<syntax::TypeId, std::string> types;
    std::map<syntax::ExprId, std::string> values;
    bool split_methods = false;
    const Sources *originals = nullptr;
    const std::set<syntax::DeclId> *omitted = nullptr;
};

void print(Emitter &, const syntax::Tree &, const syntax::File &, const Sources &);
bool identifier(std::string_view);
std::string quote(std::string_view, char delimiter = '"');
} // namespace huc::stage

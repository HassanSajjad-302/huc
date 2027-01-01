#pragma once
#include "huc/common/Options.h"
#include <span>

namespace huc::syntax {
enum class Language { Huc0, Huc1 };
using ExprId = Id<struct ExprTag>;
using DeclId = Id<struct DeclTag>;
using StmtId = Id<struct StmtTag>;
using TypeId = Id<struct TypeTag>;

enum class TokenKind {
    Name,
    Keyword,
    Builtin,
    Phase,
    Integer,
    Float,
    String,
    Character,
    CBlock,
    Punctuation,
    Invalid,
    End
};
struct Token {
    TokenKind kind;
    Span span;
    std::string_view text;
};
struct Name {
    std::string text;
    Span span;
    explicit operator bool() const { return !text.empty(); }
};
struct Path {
    std::vector<Name> parts;
    std::string str(std::string_view separator = "::") const;
    Span span() const {
        return parts.empty() ? Span{} : parts.front().span.through(parts.back().span);
    }
};
struct Attribute {
    Name name;
    std::vector<Name> args;
    bool parentheses = false;
    Span span;
};
using Attributes = std::vector<Attribute>;

struct Type {
    enum Kind { Named, Pointer, Array, Function, Error } kind = Error;
    Span span;
    Path name;
    TypeId element;
    bool writable = false;
    Name count;
    Attributes attributes;
    std::vector<TypeId> params;
    ExprId queried; // Operand of type_of in a selected HUC1 body.
    bool inferred = false;
};
struct Expr {
    enum Kind {
        Symbol,
        Literal,
        Unary,
        Binary,
        Assign,
        Conditional,
        Call,
        Member,
        Index,
        Active,
        Intrinsic,
        Old,
        Array,
        Error
    } kind = Error;
    Span span;
    Name op;
    Path path;
    std::vector<ExprId> args;
    TypeId target;
    TokenKind literal = TokenKind::Invalid;
    bool parenthesized = false;
    bool short_circuit_binary() const {
        return kind == Binary && (op.text == "&&" || op.text == "||");
    }
    bool shift() const { return kind == Binary && (op.text == "<<" || op.text == ">>"); }
    bool comparison() const;
    bool arithmetic() const; // Including the bit operators.
};
struct SwitchArm {
    Span span;
    Attributes attributes;
    std::vector<ExprId> values; // Empty only on the final else arm.
    StmtId body;
};
struct Stmt {
    enum Kind {
        Block,
        Binding,
        Expression,
        If,
        For,
        While,
        Return,
        Drop,
        Break,
        Continue,
        Goto,
        Switch,
        Error
    } kind = Error;
    Span span;
    DeclId binding;
    ExprId expr;
    StmtId init, body, otherwise;
    std::vector<StmtId> statements;
    std::vector<ExprId> updates;
    Attributes attributes, else_attributes;
    Name root, label;
    std::vector<SwitchArm> arms;
};
struct InitEntry {
    Name field; // empty for the base initializer
    ExprId value;
    Span span;
};
enum class Receiver { None, Borrow, MutBorrow, Owned, MutOwned };
struct Decl {
    enum Kind {
        Module,
        Import,
        Foreign,
        Alias,
        Structure,
        Impl,
        Function,
        Constructor,
        Copy,
        Drop,
        Field,
        Parameter,
        Variable,
        Enum,
        Enumerator,
        Union,
        Error
    } kind = Error;
    Span span;
    Name name;
    bool published = false, mut = false, forward = false;
    Receiver receiver = Receiver::None;
    Attributes attributes;
    TypeId type;
    ExprId value;
    StmtId body;
    std::vector<DeclId> members;
    std::vector<InitEntry> initializers;
    Path path;
    Name alias;
    Span c_text;
    bool implicit = false;
    bool defined_in_record = false;
    bool deferred = false; // A checked staging signature with an on-demand body.
};
struct File {
    FileId id;
    std::string module;
    std::vector<Token> tokens;
    std::vector<Span> comments;
    std::vector<DeclId> items;
    // Half-open range in the shared expression table, in operand-first order.
    uint32_t expr_begin = 0, expr_end = 0;
};
struct Tree {
    Table<TypeId, Type> types;
    Table<ExprId, Expr> exprs;
    Table<StmtId, Stmt> statements;
    Table<DeclId, Decl> decls;
};
struct Number {
    std::string digits, suffix;
    int base = 10;
    bool floating = false;
    bool valid = true;
    bool bad_separator = false;
};
Number parse_number(std::string_view);
std::optional<std::string> unescape(std::string_view);
int precedence(std::string_view op);
void lex(File &, const Sources &, Diagnostics &, std::stop_token cancel = {},
         Language = Language::Huc0);
File parse(Tree &, FileId, Sources &, Diagnostics &, Language = Language::Huc0,
           std::stop_token cancel = {});
std::string dump(const Tree &, const File &);
} // namespace huc::syntax

#include "huc/front/Syntax.h"
#include <algorithm>
#include <limits>

namespace huc::syntax {
namespace {
using K = TokenKind;
using namespace std::literals;

struct Recover {};
class Parser {
    Tree &tree;
    File &file;
    Sources &sources;
    Diagnostics &diags;
    Language language;
    std::stop_token cancel;
    size_t cursor = 0;
    unsigned depth = 0;
    static constexpr unsigned max_depth = 192;

    const Token &peek(size_t ahead = 0) const {
        return file.tokens[std::min(cursor + ahead, file.tokens.size() - 1)];
    }
    bool at(std::string_view s) const { return peek().text == s; }
    bool end() const { return peek().kind == K::End; }
    Token advance() {
        auto token = peek();
        if (!end())
            ++cursor;
        return token;
    }
    bool eat(std::string_view s) {
        if (!at(s))
            return false;
        advance();
        return true;
    }
    Span range(Span first) const {
        return cursor ? first.through(file.tokens[cursor - 1].span) : first;
    }
    static Name name(Token t) { return {std::string(t.text), t.span}; }

    [[noreturn]] void fail(D id, std::vector<std::string> values = {}) {
        diags.report(id, peek().span, std::move(values));
        throw Recover{};
    }
    void phase() {
        if (at("this"))
            fail(D::err_this);
        if (at("#") && peek(1).kind == K::Name)
            fail(D::err_directive, {"#" + std::string(peek(1).text)});
        if (language == Language::Huc0 &&
            (peek().kind == K::Phase || at("@") || at("#") || at("++") || at("--") || at("fn1") ||
             at("struct1") || at("fn0") || at("struct0")))
            fail(D::err_runtime_syntax, {std::string(peek().text)});
    }
    [[noreturn]] void expected(std::string_view what) {
        phase();
        if (at("old"))
            fail(D::err_old_position);
        fail(D::err_expected,
             {std::string(what), end() ? "end of file" : "'" + std::string(peek().text) + "'"});
    }
    Token require(std::string_view what) {
        if (!at(what))
            expected("'" + std::string(what) + "'");
        return advance();
    }
    Name identifier(bool member = false) {
        auto k = peek().kind;
        if (k == K::Name || (member && (k == K::Builtin || k == K::Keyword || k == K::Phase)))
            return name(advance());
        phase();
        if (k == K::Keyword || k == K::Builtin)
            fail(D::err_reserved_name, {std::string(peek().text), "an identifier"});
        expected("an identifier");
    }
    Path path(std::string_view separator = "::", bool member = false) {
        Path result{{identifier(member)}};
        while (eat(separator))
            result.parts.push_back(identifier(separator == "::"));
        return result;
    }
    Path module_path() {
        auto result = path(".");
        for (auto &part : result.parts) {
            if (part.text == "_")
                diags.report(D::err_reserved_name, part.span, {part.text, "a module component"});
        }
        if (result.parts.front().text == "c")
            diags.report(D::err_reserved_name, result.parts.front().span, {"c", "a namespace"});
        return result;
    }
    void synchronize(size_t start, bool file_scope) {
        if (cursor == start && !end())
            advance();
        unsigned level = 0;
        while (!end()) {
            if (!level) {
                if (eat(";"))
                    return;
                if (at("}")) {
                    if (file_scope)
                        advance();
                    return;
                }
                if (at("fn") || at("let") || at("module") || at("struct") || at("extern") ||
                    at("impl") || at("type") || at("pub") || at("return") || at("if") ||
                    at("for") || at("while") || (at("label") && peek(2).text == ":") ||
                    at("switch") || at("goto") || at("enum") || at("union"))
                    return;
            }
            if (at("{"))
                ++level;
            else if (at("}") && level > 0) {
                --level;
                if (!level) {
                    advance();
                    return;
                }
            }
            advance();
        }
    }

    struct Guard {
        Parser &p;
        Guard(Parser &p) : p(p) {
            poll(p.cancel);
            if (p.depth >= max_depth)
                p.fail(D::err_nesting_limit, {"syntax", std::to_string(max_depth)});
            ++p.depth;
        }
        ~Guard() { --p.depth; }
    };

    template <class F> void list(std::string_view close, F parse, bool empty = true) {
        if (empty && eat(close))
            return;
        for (;;) {
            parse();
            if (!eat(",")) {
                require(close);
                return;
            }
            if (eat(close))
                return;
        }
    }
    Attributes attributes() {
        Attributes out;
        if (!eat("["))
            return out;
        list(
            "]",
            [&] {
                Attribute attr;
                attr.name = identifier();
                if (eat("(")) {
                    attr.parentheses = true;
                    list(")", [&] {
                        if (peek().kind == K::Integer)
                            attr.args.push_back(name(advance()));
                        else
                            attr.args.push_back(identifier());
                    });
                }
                attr.span = range(attr.name.span);
                out.push_back(std::move(attr));
            },
            false);
        return out;
    }

    TypeId type() {
        Guard count(*this);
        auto start = peek().span;
        bool mut = eat("mut");
        TypeId base;
        if (at("fn")) {
            if (mut)
                expected("a pointer type after 'mut'");
            advance();
            Type fn{Type::Function};
            fn.attributes = attributes();
            require("(");
            list(")", [&] { fn.params.push_back(type()); });
            require("->");
            fn.element = type();
            fn.span = range(start);
            base = tree.types.add(std::move(fn));
        } else if (eat("(")) {
            base = type();
            require(")");
        } else {
            Type t{Type::Named};
            if (peek().kind == K::Builtin)
                t.name.parts.push_back(name(advance()));
            else
                t.name = path();
            if (at("<"))
                fail(D::err_runtime_syntax, {"type arguments"});
            t.span = t.name.span();
            base = tree.types.add(std::move(t));
        }
        TypeId last_pointer;
        for (unsigned suffix = 0; at("*") || at("["); ++suffix) {
            if (suffix == max_depth)
                fail(D::err_nesting_limit, {"type", std::to_string(max_depth)});
            Type t{at("*") ? Type::Pointer : Type::Array};
            t.element = base;
            if (eat("[")) {
                if (peek().kind != K::Integer)
                    fail(D::err_array_count, {std::string(peek().text)});
                t.count = name(advance());
                require("]");
            } else
                advance();
            t.span = range(start);
            base = tree.types.add(std::move(t));
            if (tree.types[base].kind == Type::Pointer)
                last_pointer = base;
        }
        if (mut) {
            if (!last_pointer)
                fail(D::err_expected, {"'*' for a writable pointee", std::string(peek().text)});
            tree.types[last_pointer].writable = true;
        }
        tree.types[base].span = range(start);
        return base;
    }

    ExprId old() {
        Expr e{Expr::Old};
        e.op = name(require("old"));
        e.args.push_back(expression());
        e.span = range(e.op.span);
        return tree.exprs.add(std::move(e));
    }
    void arguments(Expr &e) {
        require("(");
        if (at("old")) {
            auto mark = peek().span;
            e.args.push_back(old());
            if (eat(",") && !at(")")) {
                diags.report(D::err_old_position, mark);
                throw Recover{};
            }
            require(")");
        } else
            list(")", [&] { e.args.push_back(expression()); });
    }
    ExprId symbol_path() {
        Expr symbol{Expr::Symbol};
        symbol.path = path();
        symbol.op = symbol.path.parts.back();
        symbol.span = symbol.path.span();
        return tree.exprs.add(std::move(symbol));
    }
    ExprId primary() {
        auto t = peek();
        auto start = t.span;
        Expr e;
        phase();
        if (eat("(")) {
            auto inner = at("old") ? old() : expression();
            require(")");
            tree.exprs[inner].span = range(start);
            tree.exprs[inner].parenthesized = true;
            return inner;
        }
        if (eat("[")) {
            e.kind = Expr::Array;
            list("]", [&] { e.args.push_back(expression()); }, false);
        } else if (at("as") || at("ptr_as") || at("size_of") || at("align_of") ||
                   ((at("enum_as") || at("bit_as") || at("offset_of")) && peek(1).text == "<")) {
            e.kind = Expr::Intrinsic;
            e.op = name(advance());
            require("<");
            e.target = type();
            require(">");
            if (e.op.text == "offset_of") {
                require("(");
                if (!at(".")) {
                    auto &error = diags.report(
                        D::err_expected, peek().span,
                        {"a field path starting with '.'", "'" + std::string(peek().text) + "'"});
                    if (peek().kind == K::Name)
                        error.explain("write '." + std::string(peek().text) + "' here");
                    throw Recover{};
                }
                while (eat("."))
                    e.path.parts.push_back(identifier(true));
                eat(",");
                require(")");
            } else
                arguments(e);
        } else if (t.kind == K::Integer || t.kind == K::Float || t.kind == K::Character ||
                   t.kind == K::String || at("true") || at("false") || at("null")) {
            e.kind = Expr::Literal;
            e.literal = t.kind;
            e.op = name(advance());
            if (t.kind == K::String || t.kind == K::Character) {
                e.op.text.clear();
                for (;;) {
                    auto bytes = unescape(t.text);
                    if (!bytes || (t.kind == K::Character && bytes->size() != 1))
                        diags.report(
                            D::err_literal_spelling, t.span,
                            {t.kind == K::String ? "string" : "character", std::string(t.text)});
                    else
                        e.op.text += *bytes;
                    if (t.kind != K::String || peek().kind != K::String)
                        break;
                    t = advance();
                }
            }
        } else if (t.kind == K::Name)
            return symbol_path();
        else if (t.kind == K::Builtin || at("self")) {
            e.kind = Expr::Symbol;
            e.path.parts.push_back(name(advance()));
            e.op = e.path.parts.back();
        } else
            expected("an expression");
        e.span = range(start);
        return tree.exprs.add(std::move(e));
    }
    ExprId unary() {
        Guard count(*this);
        auto start = peek().span;
        if (at("+") || at("-") || at("!") || at("~") || at("&") || at("*") || at("take") ||
            at("copy")) {
            Expr e{Expr::Unary};
            e.op = name(advance());
            e.args.push_back(unary());
            e.span = range(start);
            return tree.exprs.add(std::move(e));
        }
        auto lhs = primary();
        for (unsigned i = 0;; ++i) {
            if (i > max_depth)
                fail(D::err_nesting_limit, {"postfix", std::to_string(max_depth)});
            Expr post;
            post.args.push_back(lhs);
            post.op = name(peek());
            if (at("(")) {
                post.kind = Expr::Call;
                arguments(post);
            } else if (eat("[")) {
                post.kind = Expr::Index;
                post.args.push_back(expression());
                require("]");
            } else if (at(".") || at("->")) {
                auto access = advance();
                if (access.text == "." && eat("[")) {
                    post.kind = Expr::Active;
                    post.op = identifier();
                    require("]");
                } else {
                    post.kind = Expr::Member;
                    post.path = path("::", true);
                    if (post.path.parts.size() > 1 && !at("("))
                        expected("a qualified method call");
                }
            } else
                break;
            post.span = range(start);
            lhs = tree.exprs.add(std::move(post));
        }
        return lhs;
    }

    // Type parsing consumes single angle tokens. Only expression parsing
    // combines adjacent angles into shifts and compound assignments.
    std::pair<Name, unsigned> binary_op() {
        if (!at("<") && !at(">"))
            return {name(peek()), 1};
        unsigned n = 1;
        if (peek(1).text == peek().text && peek(1).span.begin == peek().span.end)
            ++n;
        if (peek(n).text == "=" && peek(n).span.begin == peek(n - 1).span.end)
            ++n;
        auto span = peek().span.through(peek(n - 1).span);
        return {{std::string(sources.text(span)), span}, n};
    }
    ExprId expression(int min = 1) {
        Guard count(*this);
        auto start = peek().span;
        auto lhs = unary();
        for (unsigned i = 0;; ++i) {
            auto [op, n] = binary_op();
            int prec = precedence(op.text);
            if (prec < min)
                break;
            if (i == max_depth)
                fail(D::err_nesting_limit, {"expression", std::to_string(max_depth)});
            cursor += n;
            Expr e{prec == 1 ? Expr::Assign : prec == 2 ? Expr::Conditional : Expr::Binary};
            e.op = std::move(op);
            e.args.push_back(lhs);
            if (prec == 2) {
                e.args.push_back(expression());
                require(":");
            }
            e.args.push_back(expression(prec < 3 ? prec : prec + 1));
            e.span = range(start);
            lhs = tree.exprs.add(std::move(e));
        }
        return lhs;
    }

    DeclId binding(Decl::Kind kind, bool published = false, bool terminator = true) {
        Decl d{kind};
        auto start = peek().span;
        if (kind != Decl::Parameter)
            require("let");
        d.published = published;
        d.attributes = attributes();
        d.mut = eat("mut");
        d.name = identifier();
        if (at("<"))
            fail(D::err_runtime_syntax, {"generic declaration"});
        if (!eat(":"))
            fail(D::err_binding_syntax);
        d.type = type();
        if (kind != Decl::Parameter && eat("="))
            d.value = expression();
        if (terminator)
            require(";");
        d.span = range(start);
        return tree.decls.add(std::move(d));
    }
    StmtId block(std::string_view parent) {
        Guard count(*this);
        auto first = peek().span;
        if (!eat("{"))
            fail(D::err_block_required, {std::string(parent)});
        Stmt b{Stmt::Block};
        while (!end() && !at("}")) {
            auto before = cursor;
            try {
                b.statements.push_back(statement());
            } catch (Recover) {
                synchronize(before, false);
                b.statements.push_back(
                    tree.statements.add(Stmt{Stmt::Error, range(file.tokens[before].span)}));
            }
        }
        require("}");
        b.span = range(first);
        return tree.statements.add(std::move(b));
    }
    // Case values and enum initializers are deliberately smaller than
    // ordinary expressions. Keep their spans and references for diagnostics.
    ExprId integer_or_char() {
        if (at("-")) {
            Expr minus{Expr::Unary};
            minus.op = name(advance());
            if (peek().kind != K::Integer)
                expected("an integer literal");
            minus.args.push_back(primary());
            minus.span = range(minus.op.span);
            return tree.exprs.add(std::move(minus));
        }
        if (peek().kind != K::Integer && peek().kind != K::Character)
            expected("an integer or character literal");
        return primary();
    }
    DeclId enumerator(const Name &owner) {
        Decl item{Decl::Enumerator};
        item.name = identifier();
        if (eat("=")) {
            if (peek().kind == K::Name) {
                if (peek(1).text != "::")
                    expected("a qualified enumerator such as '" + owner.text +
                             "::" + std::string(peek().text) + "'");
                auto ref = symbol_path();
                if (tree.exprs[ref].path.parts.size() != 2)
                    expected("an enumerator of '" + owner.text + "'");
                if (at("+") || at("-")) {
                    Expr offset{Expr::Binary};
                    offset.op = name(advance());
                    if (peek().kind != K::Integer)
                        expected("an integer offset");
                    offset.args = {ref, primary()};
                    offset.span = range(tree.exprs[ref].span);
                    ref = tree.exprs.add(std::move(offset));
                }
                item.value = ref;
            } else
                item.value = integer_or_char();
        }
        item.span = range(item.name.span);
        return tree.decls.add(std::move(item));
    }
    SwitchArm arm(bool fallback) {
        SwitchArm arm;
        auto first = require(fallback ? "else" : "case");
        arm.attributes = attributes();
        if (!fallback) {
            do {
                if (peek().kind == K::Name)
                    arm.values.push_back(symbol_path());
                else if (at("true") || at("false"))
                    arm.values.push_back(primary());
                else
                    arm.values.push_back(integer_or_char());
            } while (eat(",") && !at("{"));
        }
        if (!at("{"))
            expected("a braced switch arm");
        arm.body = block(first.text);
        arm.span = range(first.span);
        return arm;
    }
    StmtId statement() {
        Guard count(*this);
        Name label;
        if (eat("label")) {
            label = identifier();
            if (label.text == "_")
                diags.report(D::err_reserved_name, label.span, {"_", "a label"});
            require(":");
            if (at("label")) {
                diags.report(D::err_multiple_labels, peek().span)
                    .note(D::note_declaration, label.span, {label.text});
                throw Recover{};
            }
        }
        auto result = ordinary_statement();
        tree.statements[result].label = std::move(label);
        return result;
    }
    StmtId ordinary_statement() {
        auto start = peek().span;
        if (at("{"))
            return block("statement");
        Stmt s;
        if (eat("if")) {
            s.kind = Stmt::If;
            s.attributes = attributes();
            require("(");
            s.expr = expression();
            require(")");
            s.body = block("if");
            if (eat("else")) {
                s.else_attributes = attributes();
                s.otherwise = at("if") ? statement() : block("else");
            }
        } else if (eat("switch")) {
            s.kind = Stmt::Switch;
            s.attributes = attributes();
            require("(");
            s.expr = expression();
            require(")");
            require("{");
            try {
                do {
                    s.arms.push_back(arm(false));
                } while (at("case"));
                if (at("else"))
                    s.arms.push_back(arm(true));
                require("}");
            } catch (Recover) {
                // An invalid clause belongs to the switch. Do not parse
                // later case bodies as ordinary statements in its parent.
                unsigned level = 1;
                while (!end() && level) {
                    auto token = advance();
                    if (token.text == "{")
                        ++level;
                    else if (token.text == "}")
                        --level;
                }
                s.kind = Stmt::Error;
            }
        } else if (eat("goto")) {
            s.kind = Stmt::Goto;
            s.root = identifier();
            require(";");
        } else if (eat("while")) {
            s.kind = Stmt::While;
            s.attributes = attributes();
            require("(");
            s.expr = expression();
            require(")");
            s.body = block("while");
        } else if (eat("for")) {
            s.kind = Stmt::For;
            s.attributes = attributes();
            if (!eat("("))
                fail(D::err_for_header);
            if (!at(";")) {
                Stmt init;
                auto where = peek().span;
                if (at("let")) {
                    init.kind = Stmt::Binding;
                    init.binding = binding(Decl::Variable, false, false);
                } else {
                    init.kind = Stmt::Expression;
                    init.expr = expression();
                }
                init.span = range(where);
                s.init = tree.statements.add(std::move(init));
            }
            if (!eat(";"))
                fail(D::err_for_header);
            if (!at(";"))
                s.expr = expression();
            if (!eat(";"))
                fail(D::err_for_header);
            list(")", [&] { s.updates.push_back(expression()); });
            s.body = block("for");
        } else if (at("let")) {
            s.kind = Stmt::Binding;
            s.binding = binding(Decl::Variable);
        } else if (eat("drop")) {
            s.kind = Stmt::Drop;
            s.root = at("self") ? name(advance()) : identifier();
            require(";");
        } else if (eat("return")) {
            s.kind = Stmt::Return;
            if (!at(";"))
                s.expr = expression();
            require(";");
        } else if (at("continue") || at("break")) {
            s.kind = at("continue") ? Stmt::Continue : Stmt::Break;
            advance();
            if (peek().kind == K::Name)
                s.root = identifier();
            require(";");
        } else {
            if (peek().kind == K::Name && peek(1).text == ":") {
                if (peek(2).kind == K::Name && (peek(3).text == "::" || peek(3).text == "("))
                    expected("'label' before a statement label");
                fail(D::err_binding_syntax);
            }
            s.kind = Stmt::Expression;
            s.expr = expression();
            require(";");
        }
        s.span = range(start);
        return tree.statements.add(std::move(s));
    }
    void params(Decl &d, bool member) {
        require("(");
        if (member && (at("&") || at("self") || (at("mut") && peek(1).text == "self"))) {
            auto begin = peek().span;
            bool borrow = eat("&"), mut = eat("mut");
            auto self = require("self");
            d.receiver = borrow ? (mut ? Receiver::MutBorrow : Receiver::Borrow)
                                : (mut ? Receiver::MutOwned : Receiver::Owned);
            Decl param{Decl::Parameter};
            param.name = name(self);
            param.span = range(begin);
            param.mut = mut;
            param.receiver = d.receiver;
            d.members.push_back(tree.decls.add(std::move(param)));
            if (!eat(",")) {
                require(")");
                return;
            }
        }
        list(")", [&] { d.members.push_back(binding(Decl::Parameter, false, false)); });
    }
    DeclId function(bool member, bool published) {
        auto start = require("fn").span;
        Decl d{Decl::Function};
        d.published = published;
        d.attributes = attributes();
        if (member && (at("init") || at("copy") || at("drop"))) {
            d.kind = at("init") ? Decl::Constructor : at("copy") ? Decl::Copy : Decl::Drop;
            d.name = name(advance());
        } else
            d.name = identifier();
        if (at("<"))
            fail(D::err_runtime_syntax, {"generic function"});
        params(d, member);
        if (d.kind != Decl::Constructor) {
            require("->");
            d.type = type();
        }
        if (eat(";"))
            d.forward = true;
        else {
            if (d.kind == Decl::Constructor && eat(":")) {
                while (true) {
                    InitEntry entry;
                    auto pos = peek().span;
                    if (!d.initializers.empty() || peek(1).text == "=") {
                        entry.field = identifier();
                        require("=");
                    }
                    entry.value = expression(2);
                    entry.span = range(pos);
                    d.initializers.push_back(std::move(entry));
                    if (!eat(",") || at("{"))
                        break;
                }
            }
            d.body = block("function");
        }
        d.span = range(start);
        return tree.decls.add(std::move(d));
    }
    DeclId item() {
        auto start = peek().span;
        bool published = eat("pub");
        Decl d;
        d.published = published;
        if (eat("import")) {
            d.kind = Decl::Import;
            d.path = module_path();
            if (eat("as"))
                d.alias = identifier();
            require(";");
        } else if (at("module") && !published) {
            advance();
            d.kind = Decl::Module;
            d.path = module_path();
            require(";");
        } else if (at("extern") && !published) {
            advance();
            require("\"C\"");
            if (peek().kind != K::CBlock)
                expected("a C block");
            d.kind = Decl::Foreign;
            d.c_text = advance().span;
            ++d.c_text.begin;
            --d.c_text.end;
        } else if (at("let"))
            return binding(Decl::Variable, published);
        else if (at("fn"))
            return function(false, published);
        else if (eat("type")) {
            d.kind = Decl::Alias;
            d.name = identifier();
            require("=");
            d.type = type();
            require(";");
        } else if (eat("enum")) {
            d.kind = Decl::Enum;
            d.name = identifier();
            require(":");
            d.type = type();
            require("{");
            list("}", [&] { d.members.push_back(enumerator(d.name)); }, false);
            eat(";");
        } else if (eat("union")) {
            d.kind = Decl::Union;
            d.attributes = attributes();
            d.name = identifier();
            d.forward = eat(";");
            if (!d.forward) {
                require("{");
                do {
                    Decl member{Decl::Field};
                    auto first = require("let");
                    require("mut");
                    member.mut = true;
                    member.name = identifier();
                    require(":");
                    member.type = type();
                    require(";");
                    member.span = range(first.span);
                    d.members.push_back(tree.decls.add(std::move(member)));
                } while (!at("}"));
                require("}");
                eat(";");
            }
        } else if (at("struct") || (!published && at("impl"))) {
            bool structure = advance().text == "struct";
            d.kind = structure ? Decl::Structure : Decl::Impl;
            if (structure)
                d.attributes = attributes();
            d.name = identifier();
            if (at("<"))
                fail(D::err_runtime_syntax, {"generic structure"});
            if (structure && eat(";"))
                d.forward = true;
            else {
                if (structure && eat(":"))
                    d.path = path();
                require("{");
                while (!at("}") && !end()) {
                    auto before = cursor;
                    try {
                        if (at("fn"))
                            d.members.push_back(function(true, false));
                        else if (structure && at("let"))
                            d.members.push_back(binding(Decl::Field));
                        else
                            expected("a structure member");
                    } catch (Recover) {
                        synchronize(before, false);
                    }
                }
                require("}");
                if (structure)
                    eat(";");
            }
        } else
            expected("a module item");
        d.span = range(start);
        return tree.decls.add(std::move(d));
    }

  public:
    Parser(Tree &t, File &f, Sources &s, Diagnostics &d, Language l, std::stop_token c)
        : tree(t), file(f), sources(s), diags(d), language(l), cancel(c) {}
    void parse_file() {
        if (!at("module"))
            diags.report(D::err_module_header, peek().span, {sources[file.id].logical_name});
        bool importing = true;
        while (!end()) {
            poll(cancel);
            size_t before = cursor;
            try {
                auto id = item();
                auto &decl = tree.decls[id];
                if (file.items.empty() && decl.kind == Decl::Module) {
                    file.module = decl.path.str(".");
                    sources.set_module(file.id, file.module);
                } else if (decl.kind == Decl::Import) {
                    if (!importing)
                        diags.report(D::err_late_import, decl.span, {decl.path.str(".")});
                } else
                    importing = false;
                file.items.push_back(id);
            } catch (Recover) {
                synchronize(before, true);
                file.items.push_back(
                    tree.decls.add(Decl{Decl::Error, range(file.tokens[before].span)}));
            }
        }
    }
};
} // namespace
File parse(Tree &t, FileId id, Sources &s, Diagnostics &d, Language l, std::stop_token c) {
    File file{id};
    lex(file, s, d, c);
    Parser(t, file, s, d, l, c).parse_file();
    return file;
}
} // namespace huc::syntax

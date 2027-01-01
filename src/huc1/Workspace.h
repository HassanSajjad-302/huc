#pragma once
#include "huc/front/Check.h"
#include "huc1/Session.h"

namespace huc::stage {
// A workspace lives for one expansion. Each prepared fragment gets a
// distinct syntax range. A diagnostic can therefore cross preparations
// without guessing which source a numeric position belongs to.
class Workspace {
  public:
    front::Program program;
    mir::Unit mir;
    interp::Evaluator evaluator{program, mir};

  private:
    Session &session;
    Sources arena;
    Diagnostics diagnostics;
    foreign::Session foreign;
    front::Preparation checker;
    enum class Purpose { Program, CompilerImport, Private };
    Purpose module_purpose() const;
    struct Piece {
        Text text;
        syntax::File syntax;
        Purpose purpose;
        uint32_t type_begin = 0, type_end = 0;
        std::vector<syntax::ExprId> inferred;
        std::map<uint32_t, std::pair<ModuleId, syntax::DeclId>> namespaces;
        std::map<syntax::TypeId, std::string> spellings;
    };
    std::map<FileId, Piece> pieces;
    std::vector<FileId> output_order;
    struct Suspended {
        syntax::DeclId declaration;
        size_t first_symbol, first_reference;
        std::set<front::TypeId> layouts;
    };
    std::map<FileId, Suspended> waiting;
    syntax::DeclId check_piece(Piece &, bool external = false, front::SymbolId activation = {},
                               const Suspended *resume = nullptr);
    void resume_ready();
    bool resuming = false;
    void prepare_record(front::TypeId, Span);
    bool synchronizing = false;
    void resolve_spellings(Piece &);
    std::map<std::string, foreign::Position> positions;
    std::map<std::string, front::SymbolId> expressions;
    std::set<syntax::DeclId> omitted;
    TypeNames foreign_aliases;
    std::map<front::TypeId, front::SymbolId> alias_symbols;
    std::map<ModuleId, TypeNames> type_views;
    std::set<std::string> generated_aliases;
    struct LayoutAlias {
        front::SymbolId symbol;
        std::vector<syntax::DeclId> mentions, uses, inferred;
    };
    std::map<std::pair<std::string, front::TypeId>, LayoutAlias> layout_aliases;
    std::set<front::TypeId> queried_layouts;
    void select_layouts();
    void import_type(ModuleId, front::TypeId, Span);
    struct Requirement {
        Span missing, operation;
        std::set<Requirement *> parents;
    };
    struct CContext {
        foreign::Position definition;
        std::map<front::TypeId, Requirement *> types;
    };
    std::map<OriginId, CContext> views;
    std::map<std::pair<std::string, front::TypeId>, Requirement> requirements;
    std::optional<bool> complete(front::TypeId, Span);
    CContext *context(OriginId);
    bool need(Requirement &, front::TypeId, Span);
    std::map<front::SymbolId, syntax::DeclId> reservations;
    void select_sections();
    void spell_values(const Piece &, Emitter &) const;
    // The dependency graph has one node per conditional definition.
    // A missing owner is a program root. Compiler operations never add edges.
    struct Requirements {
        std::vector<syntax::DeclId> declarations;
        std::vector<front::SymbolId> references;
        bool c_library = false;
    };
    std::map<front::SymbolId, Requirements> needs;
    std::set<front::SymbolId> retained;
    std::vector<syntax::DeclId> library_c;
    bool retain_c = false;
    void require(Requirements &);
    void track(syntax::DeclId, size_t first_symbol, size_t first_reference, uint32_t expr_begin,
               uint32_t expr_end);
    unsigned serial = 0;
    std::string space;
    void consume(Tokens &, Purpose);
    Piece &parse_piece(Text, Purpose);
    syntax::DeclId accept(Text, Purpose, bool prefix, bool external = false,
                          front::SymbolId activation = {});
    void check_errors();
    void check_compiler_imports();

  public:
    explicit Workspace(Session &);
    void initialize();
    void handles();
    void reserve(ModuleId, View header, size_t head);
    void definition(ModuleId, View);
    void sync();
    void print_program();
    const mir::Body *function(front::SymbolId);
    const mir::Body *destructor(front::TypeId);
    front::TypeId resolve(ModuleId, std::string_view, Span);
    std::string spelling(front::TypeId, ModuleId context = {}) const;
    std::string spell(ModuleId, front::TypeId, Span);
    void carry(Binding &, ModuleId, Span);
    foreign::Position position(ModuleId) const;
    void request_view(const Context &, std::string instance, const std::vector<Binding> &, Span);
    void check_c_name(const Context &, const Token &);
    void check_c_target(foreign::DeclId, ModuleId, Span);
    bool foreign_type(const Context &, const Token &);
    std::string foreign_identity(foreign::DeclId) const;
    syntax::ExprId literal_expression(ModuleId, View);
    int rank(ModuleId, syntax::ExprId, front::TypeId);
    front::SymbolId compiler(ModuleId, View, bool forward, front::SymbolId activation = {});
    front::SymbolId expression(Text, Context &, Span, bool probe = false);
    front::SymbolId port(ModuleId, std::string_view key, const Binding &);
    PrintedRange location(Span) const;
    void report(const Diagnostics &);
};
} // namespace huc::stage

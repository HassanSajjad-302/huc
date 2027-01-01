#pragma once
#include "huc/common/Numbers.h"
#include "huc/front/Check.h"
#include <span>

namespace huc::front {
enum class On {
    Structure,
    Function,
    Init,
    Copy,
    Drop,
    FunctionType,
    Field,
    Local,
    Global,
    Parameter,
    Branch,
    Loop,
    Union
};
struct Label {
    StmtId statement;
    SymbolId symbol;
    size_t bindings;
};
struct Scope {
    std::map<std::string, Label, std::less<>> labels;
    std::vector<DeclId> declarations;
    size_t seen = 0;
    std::map<std::string, SymbolId, std::less<>> locals;
    SymbolId result;
};

// Only the current lexical context changes when a declaration requests
// another definition. All identities and accumulated facts remain shared.
struct CheckingContext {
    ModuleId module;
    std::string space;
    foreign::Position boundary;
    SymbolId function;
    TypeId owner;
    std::vector<StmtId> loops;
    unsigned nesting = 0;
    std::vector<Scope> scopes;
    ExprId active_statement, base_entry, pointer_cast;
    bool allow_wait = false;
    std::vector<TypeId> held;
};

class Checker : private CheckingContext {
    friend class Preparation;
    Program &p;
    syntax::Tree &tree;
    Types &types;
    Table<SymbolId, Symbol> &symbols;
    Sources &sources;
    Diagnostics &d;
    foreign::Session &c;
    const AnalysisRequest &req;
    CheckOptions options;

    // Only HUC aliases explicitly named across sections of this file
    // can supply a layout. No C lookup consults these tables.
    std::map<foreign::UnitId, foreign::Position> section_positions;
    std::map<SymbolId, foreign::UnitId> alias_sections;
    std::map<std::pair<foreign::UnitId, TypeId>, std::set<foreign::UnitId>> supplied_layouts;
    std::map<Span, TypeId> direct_c_types;
    void use_alias(SymbolId, TypeId);
    bool complete_here(TypeId, Span) const;
    using ImportKey = std::tuple<foreign::UnitId, std::string, foreign::TypeId, unsigned>;
    std::map<ImportKey, SymbolId> imported;
    std::map<std::string, TypeId> c_records;
    std::map<std::string, SymbolId> exports;
    std::vector<SymbolId> forwards;
    struct EarlyAnswer {
        Span site;
        bool copyable, answer;
    };
    std::map<TypeId, std::vector<EarlyAnswer>> early;
    std::map<DeclId, std::vector<TypeId>> waiting;
    void prepare_record(TypeId, Span);
    bool early_property(TypeId, bool copyable) const;
    void explain_property(Diagnostic &, TypeId, bool copyable) const;
    void finish_structure(DeclId);
    struct NameBinding {
        SymbolId symbol;
        TypeId qualifier;
    };
    std::map<ExprId, NameBinding> resolved_names;
    // The written type reached by each alias use, resolved in its defining scope.
    std::vector<syntax::TypeId> alias_targets;
    std::vector<Span> requirements;
    struct Failure {
        D code;
        Span site;
        std::vector<std::string> values;
    };
    struct Guarded {
        Span span;
        std::string op, part;
    };

  public:
    Checker(Program &program, Sources &s, Diagnostics &d, foreign::Session &c,
            const AnalysisRequest &req, CheckOptions options)
        : p(program), tree(p.tree), types(p.types), symbols(p.symbols), sources(s), d(d), c(c),
          req(req), options(options), requirements(program.exprs.size()) {}
    void run();
    void check_next(DeclId id);

  private:
    struct Depth {
        Checker &checker;
        explicit Depth(Checker &ctx) : checker(ctx) { ++checker.nesting; }
        ~Depth() { --checker.nesting; }
    };
    std::string text(Span where) const { return std::string(sources.text(where)); }
    std::string text(ExprId e) const { return text(tree.exprs[e].span); }
    Span where(ExprId e) const { return tree.exprs[e].span; }
    TypeId type_of(ExprId e) const { return p.expr(e).result_type(); }
    Diagnostic &type_error(D, ExprId, TypeId, std::vector<std::string> values);
    void finish_file();
    Attributes attributes(const syntax::Attributes &, On);
    SymbolId declare(DeclId, SymbolKind, TypeId type = {}, TypeId container = {});
    void bind(DeclId, SymbolId);
    void record_type_use(Span, TypeId);
    Diagnostic &duplicate(syntax::Name name, SymbolId prev);
    syntax::TypeId target_alias(syntax::TypeId, syntax::TypeId) const;
    void refer(Span, SymbolId);
    SymbolId lookup(const syntax::Path &, TypeId *qualifier = nullptr);
    NameBinding resolve_name(ExprId);
    SymbolId foreign_name(const syntax::Name &);
    TypeId foreign_type(foreign::TypeId);
    TypeId type(syntax::TypeId, std::string_view inline_field = {});
    void structure(DeclId);
    void enumeration(DeclId);
    std::optional<Integer> literal_value(ExprId);
    void collect_labels(StmtId);
    void jump(StmtId);
    void switch_statement(StmtId);
    void resolve_offset(ExprId, TypeId);
    void add_field(DeclId);
    void check_field_defaults();
    void add_function(DeclId, bool in_impl = false, SymbolId activation = {});
    void check_override(SymbolId, SymbolId);
    void check_function(DeclId, size_t preceding_fields);
    void check_init(SymbolId, size_t preceding_fields);
    void finish_init(SymbolId);
    void check_variable(DeclId, bool global = false);
    TypeId infer(syntax::TypeId pattern, TypeId actual);
    void statement(StmtId, bool scope = true);
    SymbolId result_local() const;
    void local(SymbolId);
    SymbolId read_only_cause(ExprId) const;
    void check_default(TypeId, Span, bool base = false);
    void explain_default(Diagnostic &, TypeId);
    bool require_object(TypeId, Span, std::string_view use, bool allow_abstract = false);
    TypeId array_type(TypeId, uint64_t count, Span);
    void layout_record(TypeId);
    void check_projection(ExprId);
    bool runs_init(TypeId, ExprId) const;
    foreign::TypeId representation(TypeId);
    bool c_signature(TypeId, bool behind_pointer = false) const;
    void check_global_initializers();
    void check_exports();
    enum class Literal : char { Unasked, No, Exact, Contextual };
    std::vector<Literal> literals;
    bool literal_only(ExprId);
    Literal find_literals(ExprId);
    bool negative_literal(ExprId) const;
    std::optional<Integer> exact(ExprId, TypeId context = {}, Failure *why = nullptr);
    std::optional<Integer> checked_number(ExprId, TypeId context = {});
    TypeId default_type(ExprId, const Integer &) const;
    enum class UseDefault { Rank, Bind };
    TypeId default_type(std::span<const ExprId> shared, UseDefault);
    TypeId number(ExprId, TypeId expected);
    std::optional<Integer> compared(ExprId, TypeId other);
    void check_shift(ExprId count, TypeId left);
    bool zero_divisor(ExprId division, TypeId context);
    void check_divisor(ExprId division, TypeId context);
    std::string misfit(ExprId, TypeId);
    TypeId hint(ExprId);
    TypeId literal(ExprId, TypeId expected);
    TypeId expression(ExprId, TypeId expected = {}, bool callee = false);
    void convert(ExprId, TypeId destination);
    void condition(ExprId);
    void transfer(ExprId, TypeId destination, bool base = false);
    void consume(ExprId, bool base = false);
    void check_move(ExprId, bool base = false);
    void check_read(ExprId);
    SymbolId lifetime_target(ExprId, D);
    void writable(ExprId, std::string_view action);
    TypeId unary(ExprId, TypeId);
    TypeId binary(ExprId, TypeId);
    TypeId assignment(ExprId);
    TypeId conditional(ExprId, TypeId);
    TypeId member(ExprId, bool callee);
    TypeId index(ExprId);
    TypeId intrinsic(ExprId, TypeId);
    TypeId storage(ExprId, std::string_view);
    TypeId symbol(ExprId, TypeId, bool callee);
    TypeId call(ExprId, TypeId);
    TypeId array_literal(ExprId, TypeId);
    TypeId method_type(SymbolId, TypeId qualifier, bool slot);
    SymbolId resolve_init(TypeId, ExprId);
    TypeId array_hint(ExprId);
    int argument_rank(ExprId, TypeId);
    void check_arguments(ExprId, TypeId, size_t skip);
    SymbolId register_function(DeclId, TypeId, Attributes, bool);
    void validate_signature(TypeId, Span);
    void check_old(ExprId, Guarded, ExprId, unsigned = 0);
    std::vector<bool> old_checked;
    void mark_exact(ExprId, TypeId, uint64_t bits);
    bool intrinsic_name(std::string_view) const;
};
} // namespace huc::front

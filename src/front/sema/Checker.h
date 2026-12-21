#pragma once
#include "huc/common/Numbers.h"
#include "huc/front/Check.h"
#include <functional>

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

class Checker {
    Program &p;
    syntax::Tree &tree;
    Types &types;
    Table<SymbolId, Symbol> &symbols;
    Sources &sources;
    Diagnostics &d;
    foreign::Session &c;
    const AnalysisRequest &req;

    ModuleId module;
    std::string space;
    foreign::Position boundary;
    SymbolId function;
    TypeId owner;
    std::vector<StmtId> loops;
    unsigned nesting = 0;
    std::vector<Scope> scopes;
    std::vector<std::function<void()>> pending;
    std::map<std::tuple<foreign::UnitId, std::string, foreign::TypeId>, SymbolId> imported;
    std::map<std::string, TypeId> c_records;
    std::map<std::string, SymbolId> exports;
    std::map<TypeId, unsigned> layouts;
    std::vector<SymbolId> forwards;
    std::vector<SymbolId> constructors;
    std::map<ExprId, std::optional<Integer>> integers;
    struct NameBinding {
        SymbolId symbol;
        TypeId qualifier;
    };
    std::map<ExprId, NameBinding> resolved_names;
    std::vector<Span> requirements;
    ExprId active_statement;
    ExprId base_entry;
    ExprId pointer_cast;
    struct Guarded {
        Span span;
        std::string op, part;
    };

  public:
    Checker(Program &program, Sources &s, Diagnostics &d, foreign::Session &c,
            const AnalysisRequest &req)
        : p(program), tree(p.tree), types(p.types), symbols(p.symbols), sources(s), d(d), c(c),
          req(req), requirements(program.exprs.size()) {}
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
    void duplicate(syntax::Name name, SymbolId prev);
    void refer(Span, SymbolId);
    SymbolId lookup(const syntax::Path &, bool report = true, TypeId *qualifier = nullptr);
    NameBinding resolve_name(ExprId);
    SymbolId foreign_name(const syntax::Name &, bool report);
    TypeId foreign_type(foreign::TypeId);
    TypeId type(syntax::TypeId);
    void structure(DeclId);
    void enumeration(DeclId);
    std::optional<Integer> literal_value(ExprId);
    void collect_labels(StmtId);
    void jump(StmtId);
    void switch_statement(StmtId);
    void resolve_offset(ExprId, TypeId, foreign::Position);
    void add_field(DeclId);
    void add_function(DeclId, bool in_impl = false);
    void check_override(SymbolId, SymbolId);
    void check_body(SymbolId);
    void finish_init(SymbolId);
    void check_variable(DeclId, bool global = false);
    void statement(StmtId, bool scope = true);
    SymbolId result_local() const;
    void local(SymbolId);
    void check_default(TypeId, Span, bool base = false);
    bool require_c_layout(const Type &, foreign::Position, Span, std::string_view use);
    void require_object(TypeId, Span, std::string use, bool allow_abstract = false);
    bool layout(TypeId, Span, bool require);
    void layout_record(TypeId);
    void check_projections();
    void finish_assignments();
    bool runs_init(TypeId, ExprId) const;
    foreign::TypeId representation(TypeId);
    bool c_signature(TypeId, bool behind_pointer = false) const;
    void check_global_initializers();
    void check_exports();
    std::optional<Integer> exact(ExprId);
    TypeId hint(ExprId);
    TypeId literal(ExprId, TypeId expected);
    TypeId expression(ExprId, TypeId expected = {}, bool callee = false);
    void convert(ExprId, TypeId destination);
    void condition(ExprId);
    void transfer(ExprId, TypeId destination, bool base = false);
    void consume(ExprId, bool base = false);
    void check_move(ExprId, bool base = false);
    void check_read(ExprId);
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
    void prepare_argument(ExprId);
    SymbolId register_function(DeclId, TypeId, Attributes, bool);
    void validate_signature(TypeId, Span);
    void check_old(ExprId, Guarded, ExprId, unsigned = 0);
    std::vector<bool> old_checked;
    void mark_exact(ExprId, TypeId);
    bool intrinsic_name(std::string_view) const;
};
} // namespace huc::front

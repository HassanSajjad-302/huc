#pragma once
#include "huc/front/Modules.h"
#include <limits>
#include <map>
#include <tuple>
#include <unordered_map>

namespace huc::front {
using SymbolId = Id<struct SymbolTag>;
using TypeId = Id<struct TypeTag>;
using syntax::DeclId;
using syntax::ExprId;
using syntax::Receiver;
using syntax::StmtId;

// Builtins have stable well-known IDs within the type arena, including two
// sentinels that cannot inhabit storage (an error and an untyped null).
enum class Builtin : unsigned {
    Error,
    Void,
    Never,
    Null,
    Bool,
    Char,
    I8,
    I16,
    I32,
    I64,
    U8,
    U16,
    U32,
    U64,
    F32,
    F64
};
constexpr TypeId builtin(Builtin b) {
    return {static_cast<uint32_t>(b)};
}
inline constexpr TypeId error_type = builtin(Builtin::Error), void_type = builtin(Builtin::Void),
                        never_type = builtin(Builtin::Never), null_type = builtin(Builtin::Null),
                        bool_type = builtin(Builtin::Bool), char_type = builtin(Builtin::Char),
                        i32_type = builtin(Builtin::I32), u32_type = builtin(Builtin::U32);
// Two aliases that follow the pointer width. Every target so far has 64 bits.
inline constexpr TypeId isize_type = builtin(Builtin::I64), usize_type = builtin(Builtin::U64);

enum class Kind {
    Invalid,
    Void,
    Never,
    Null,
    Bool,
    Integer,
    Float,
    Pointer,
    Array,
    Record,
    Enum,
    Function
};
enum class Convention { Native, C, Slot };
struct Signature {
    TypeId result;
    std::vector<TypeId> parameters;
    Convention calling = Convention::Native;
    bool variadic = false;
    auto operator<=>(const Signature &) const = default;
};

struct Type {
    Kind kind = Kind::Invalid;
    std::string name;
    uint64_t size = 0;
    unsigned align = 1;
    unsigned explicit_align = 0;
    bool is_signed = false;
    bool advanced = false;
    bool copyable = true;
    bool relocatable = true;
    bool complete = true; // False until a record, array or enum has its layout.
    bool open = false;    // C left out the length of the array at its end.
    bool writable = false;
    TypeId element; // Pointee, array element or enum representation.
    uint64_t count = 0;
    Signature signature;
    foreign::TypeId foreign;
    foreign::TypeId representation;
    Span foreign_declaration;
    SymbolId declaration;
    TypeId base;
    bool inheritable = false;
    bool dynamic = false;
    bool abstract = false;
    bool is_union = false;
    // A closed enum records every spelling in members and one original
    // declaration per distinct representation in enumerators.
    std::map<uint64_t, SymbolId> enumerators;
    std::vector<SymbolId> fields;
    std::map<std::string, SymbolId, std::less<>> members;
    std::vector<SymbolId> constructors;
    SymbolId copy, drop;
    SymbolId self; // Names the object in field defaults, if there are any.
    std::vector<SymbolId> slots;
    int drop_slot = -1;
    bool numeric() const { return kind == Kind::Integer || kind == Kind::Float; }
    uint64_t mask() const { return size >= 8 ? UINT64_MAX : (uint64_t{1} << (size * 8)) - 1; }
    bool native_union() const { return is_union && !foreign; }
    bool aggregate() const { return kind == Kind::Record || kind == Kind::Array; }
    bool pointer() const { return kind == Kind::Pointer; }
    bool callable() const { return kind == Kind::Function; }
    bool slot() const { return callable() && signature.calling == Convention::Slot; }
    bool condition() const { return kind == Kind::Bool || pointer() || callable(); }
    bool object() const {
        return kind != Kind::Invalid && kind != Kind::Void && kind != Kind::Never &&
               kind != Kind::Null;
    }
};

class Types {
  public:
    Types();
    TypeId named(std::string_view) const;
    TypeId pointer(TypeId to, bool writable);
    TypeId array(TypeId element, uint64_t count);
    TypeId function(Signature);
    TypeId record(std::string name, SymbolId declaration);
    TypeId enumeration(std::string name, SymbolId declaration, TypeId repr);
    bool bit_castable(TypeId type) const;
    TypeId integer(unsigned bytes, bool sign) const;
    TypeId common(TypeId a, TypeId b);
    int rank(TypeId source, TypeId destination) const;
    // The steps from a structure up to its base, or -1.
    int distance(TypeId type, TypeId base) const;
    bool derived(TypeId type, TypeId base) const { return distance(type, base) >= 0; }
    const Type &operator[](TypeId id) const { return data_[id ? id : error_type]; }
    Type &operator[](TypeId id) { return data_[id ? id : error_type]; }
    size_t size() const { return data_.size(); }

  private:
    Table<TypeId, Type> data_;
    std::map<std::string, TypeId, std::less<>> builtins_;
    std::map<std::pair<TypeId, bool>, TypeId> pointers_;
    std::map<std::pair<TypeId, uint64_t>, TypeId> arrays_;
    std::map<Signature, TypeId> functions_;
};

struct Attributes {
    bool noinit = false, result = false, nocopy = false, norelocate = false, fieldwise = false;
    bool base = false, virtual_ = false, abstract = false, override_ = false;
    bool inline_ = false, noinline = false, cold = false, noalias = false, exported = false,
         kernel = false;
    bool likely = false, unlikely = false;
    Convention calling = Convention::Native;
    unsigned align = 0, pack = 0, unroll = 0;
    std::optional<unsigned> bits;
};
struct FieldInit {
    SymbolId field;     // empty denotes base
    ExprId value;       // empty denotes a default
    SymbolId parameter; // fieldwise direct binding
};
enum class SymbolKind {
    Error,
    Type,
    Alias,
    Function,
    Global,
    Local,
    Parameter,
    Field,
    Constant,
    Label
};

struct Symbol {
    SymbolKind kind = SymbolKind::Error;
    std::string name, qualified;
    Span span;
    TypeId type;
    ModuleId module;
    DeclId declaration, definition;
    TypeId owner;
    Attributes attrs;
    bool published = false, mut = false, volatile_ = false, under_aligned = false;
    bool constant = false;
    bool thread_local_storage = false;
    bool weak = false; // A C symbol that can be absent. Its address is then null.
    bool foreign_alias = false;
    foreign::DeclId foreign;
    SymbolId link_symbol; // One representative for declarations of the same external symbol.
    uint64_t value = 0;
    uint64_t bit_offset = 0;
    unsigned alignment = 1;
    Receiver receiver = Receiver::None;
    int slot = -1;
    std::vector<SymbolId> params;
    std::vector<FieldInit> initializers;
    bool tracked() const { return kind == SymbolKind::Local || kind == SymbolKind::Parameter; }
    bool is_type() const { return kind == SymbolKind::Type || kind == SymbolKind::Alias; }
    bool borrowed() const {
        return receiver == Receiver::Borrow || receiver == Receiver::MutBorrow;
    }
};

// Typed expression operations are independent of the surface tokens. The HIR
// table is indexed by the syntax node that contributed each operation.
enum class Op {
    Invalid,
    Value,
    String,
    Function,
    Variable,
    Field,
    Index,
    Deref,
    Address,
    Unary,
    Binary,
    Conditional,
    Assign,
    Cast,
    Slice,
    Array,
    Call,
    Construct,
    LogicalCopy,
    Take,
    Old,
    InitAt,
    DropAt,
    VolatileLoad,
    VolatileStore,
    Active,
    SetActive,
    Layout,
    BitCast,
    TypeName
};
enum class Transfer { Observe, Read, Copy, Relocate, Direct, LogicalCopy, Take, Discard };
struct HirExpr {
    Op op = Op::Invalid;
    TypeId type = error_type;
    TypeId convert_to;
    SymbolId symbol; // referenced object, field, function, or chosen initializer
    SymbolId root;   // local reached by inline projections, empty through a pointer
    bool checked = false;
    bool place = false, writable = false, exact = false, unaligned = false, bit_field = false;
    bool volatile_ = false, dispatch = false, member_call = false, arrow = false;
    bool constant = false; // `bits` or `bytes` is the value. Operands still run.
    uint64_t bits = 0;
    std::string bytes;
    Transfer transfer = Transfer::Observe;
    TypeId result_type() const { return convert_to ? convert_to : type; }
};

struct HirArm {
    Attributes attrs;
    std::vector<uint64_t> values;
};
struct HirStmt {
    Attributes attrs, else_attrs;
    SymbolId symbol;
    SymbolId result;
    StmtId target;                 // Resolved label or enclosing loop for an exit.
    std::vector<SymbolId> leaving; // Declaration order, for goto cleanup.
    std::vector<HirArm> arms;
};
struct Reference {
    Span span;
    SymbolId symbol;
    bool declaration = false;
};
// Target data for a global initializer. A relocation names storage plus
// a byte addend. Its final address is never a host pointer. Record parts
// follow the fieldwise initializer, including the base when present.
struct InitialData {
    enum Kind { Scalar, Symbol, String, Bytes, Array, Repeat, Record, Zero, Unwritten };
    Kind kind = Scalar;
    TypeId type;
    uint64_t bits = 0;
    SymbolId symbol; // Addressed declaration, or fieldwise initializer.
    std::string bytes;
    std::vector<InitialData> parts;
    bool symbolic() const { return kind == Symbol || kind == String; }
};

struct Program {
    syntax::Tree tree;
    Graph graph;
    Types types;
    Table<SymbolId, Symbol> symbols;
    std::map<std::string, SymbolId, std::less<>> registry;
    std::vector<SymbolId> globals, functions;
    std::map<SymbolId, InitialData> initializers;
    // Bytes available to an open member that ends inside its owner.
    // This also preserves the limit of a flattened anonymous member.
    std::map<SymbolId, uint64_t> fixed_member_sizes;
    // A later definition must not make layout available at an earlier use.
    // Inline expressions are checked in the completed structure's context.
    std::set<Span> incomplete_uses;
    SymbolId entry;
    std::vector<Reference> references;
    // A type request during expression checking may append declarations.
    // References into the outer expression must survive those additions.
    std::deque<HirExpr> exprs;
    std::deque<HirStmt> statements;
    std::deque<SymbolId> bindings;
    std::deque<TypeId> type_refs;
    std::map<foreign::TypeId, TypeId> foreign_types;
    void allocate_hir();
    HirExpr &expr(ExprId id) { return exprs.at(id.index); }
    const HirExpr &expr(ExprId id) const { return exprs.at(id.index); }
    HirStmt &stmt(StmtId id) { return statements.at(id.index); }
    const HirStmt &stmt(StmtId id) const { return statements.at(id.index); }
    SymbolId binding(DeclId id) const { return bindings.at(id.index); }
    // A named place followed by direct field selections. A union,
    // index or pointer access breaks the path even for a known address.
    SymbolId direct_root(ExprId) const;
    SymbolId member(TypeId type, std::string_view name) const;
    SymbolId default_init(TypeId type) const;
    const syntax::Decl &definition(SymbolId id) const;
    std::string dump_hir() const;

    // The parser sees importers first. Visit dependencies first so that a
    // fact about a fixed initializer is available at its uses across files.
    template <class F> void each_checked_expression(F visit) const {
        for (auto module : graph.order) {
            auto &file = graph.modules[module].syntax;
            for (uint32_t i = file.expr_begin; i < file.expr_end; ++i)
                if (exprs[i].checked)
                    visit(ExprId{i});
        }
    }

    // These operands run in source order before the rest of the full
    // expression. The checker rejects nested or guarded old expressions
    // and folds markers inside exact integers before they need storage.
    template <class F> void each_old(ExprId id, const F &visit) const {
        auto &e = tree.exprs[id];
        if (e.kind == syntax::Expr::Old) {
            if (expr(id).op == Op::Old)
                visit(id, e.args.front());
        } else
            for (auto arg : e.args)
                each_old(arg, visit);
    }

    // Visit the values needed to form &place, in evaluation order. In
    // &a[i].field an inline array supplies only storage, but a pointer
    // base and the index both supply values.
    template <class F> void each_address_input(ExprId place, const F &visit) const {
        const auto &h = expr(place);
        if (h.op == Op::Variable)
            return;
        const auto &args = tree.exprs[place].args;
        if (h.op == Op::Field || h.op == Op::Index) {
            if (h.arrow)
                visit(args[0]);
            else
                each_address_input(args[0], visit);
            if (h.op == Op::Index)
                visit(args[1]);
        } else
            visit(h.op == Op::Deref ? args[0] : place);
    }
};
} // namespace huc::front

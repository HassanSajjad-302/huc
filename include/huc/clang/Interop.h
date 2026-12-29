#pragma once

// The language frontend depends solely on these value records. No Clang AST
// object, source location, or target-specific LLVM attribute may escape here.
#include "huc/common/Options.h"
#include <memory>

namespace huc::foreign {
using UnitId = Id<struct UnitTag>;
using TypeId = Id<struct TypeTag>;
using DeclId = Id<struct DeclTag>;
struct Position {
    UnitId unit;
    uint32_t block = 0; // 0 denotes imports. The end of a C unit is a separate boundary.
};
struct Import {
    UnitId unit;
    bool reexport = false;
    Span source;
};
struct Unit {
    std::string name;
    std::filesystem::path directory;
    std::vector<Span> blocks;
    std::vector<Import> imports;
};
enum class Kind {
    Invalid,
    Void,
    Bool,
    Char,
    Signed,
    Unsigned,
    Float,
    Pointer,
    Function,
    Array,
    Record
};
struct Field {
    std::string name;
    TypeId type;
    uint64_t bit_offset;
    std::optional<unsigned> width;
    bool fixed = false;
    bool is_volatile = false;
    bool anonymous = false;
    Span declaration;
};
struct Type {
    Kind kind = Kind::Invalid;
    std::string spelling;
    uint64_t size = 0;
    unsigned align = 1;
    TypeId element; // array element, pointee, or result of a function
    uint64_t count = 0;
    std::vector<TypeId> params;
    std::vector<Field> fields;
    bool read_only = false;
    bool is_volatile = false;
    bool variadic = false;
    bool is_union = false;
    bool no_return = false;
    std::string identity;
    Position completed;
    Span declaration;

    // A definition can have size zero. Visibility of that definition
    // at a particular use is a separate question for Session::complete.
    bool defined_record() const { return kind == Kind::Record && completed.block != UINT32_MAX; }
};
enum class Entity { Type, Function, Constant, Global };
struct Decl {
    Entity kind;
    std::string name;
    TypeId type;
    UnitId unit;
    bool fixed = false;
    bool is_volatile = false;
    bool returns_twice = false;
    bool no_return = false;
    uint64_t constant = 0;
    Span span;
    bool thread_local_storage = false;
    bool weak = false;      // All C units allow the symbol to be absent.
    bool alias = false;     // A C alias can share an address with a different link name.
    std::string link_name;  // Empty for a name private to its C unit.
    unsigned alignment = 1; // A variable's alignment can differ from its type's.
};
struct External {
    Span declaration;
    TypeId type;
    bool function = false;
    bool definition = false;
    bool no_return = false;
};
struct MemberLayout {
    TypeId type;
    unsigned align = 0;
    std::optional<unsigned> width;
    bool unnamed = false;
};
struct Input {
    std::string path, digest;
    auto operator<=>(const Input &) const = default;
};
struct Edge {
    std::string module;
    bool reexport = false;
    auto operator<=>(const Edge &) const = default;
};
struct Dependency {
    std::string module;
    std::filesystem::path directory;
    std::vector<Edge> imports;
    std::vector<Input> files;
    std::vector<Input> queries;
    std::string configuration;
    auto operator<=>(const Dependency &) const = default;
};
struct Record {
    std::vector<Dependency> units;
};
struct Options {
    TargetConfig target;
    CSettings settings;
    OptimizationLevel optimization = OptimizationLevel::O0;
    bool emit = true;
    bool debug = false;
    uint64_t epoch = 0;
    std::shared_ptr<const Record> record;
};

// Locations are interpreted in the context of one immutable compilation.
Options configuration(const AnalysisRequest &, Diagnostics &, bool emit, bool debug);

class Session {
  public:
    Session(Sources &, Diagnostics &, Options);
    ~Session();
    Session(const Session &) = delete;
    UnitId parse(Unit unit);
    // Freeze C identity before HUC resolves any names. Visibility and
    // completion remain position-dependent queries on the frozen graph.
    void check_imports();
    bool keyword(std::string_view) const;
    bool char_is_signed() const;
    bool macro(Position, std::string_view) const;
    std::vector<External> external(std::string_view link_name);
    DeclId lookup(Position where, std::string_view name, Span use, bool diagnose = true);
    const Type &type(TypeId id) const;
    const Decl &decl(DeclId id) const;
    const Dependency &dependencies(UnitId id) const;
    bool complete(TypeId id, Position where) const;
    size_t unit_count() const;
    const Options &options() const;
    std::string serialize() const;
    void validate() const;
    TypeId scalar(Kind kind, unsigned size);
    TypeId record(std::span<const MemberLayout> fields, unsigned pack, unsigned align,
                  bool is_union = false);
    TypeId array(TypeId element, uint64_t count);
    TypeId function(TypeId result, std::span<const TypeId> args, bool variadic = false);
    static std::string digest(std::string_view bytes);
    struct Impl;

  private:
    friend class Bridge;
    std::unique_ptr<Impl> impl_;
};
} // namespace huc::foreign

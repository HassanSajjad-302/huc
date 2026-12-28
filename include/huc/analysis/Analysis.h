#pragma once
#include "huc/common/Options.h"

namespace huc {
struct SymbolInfo {
    enum class Kind {
        Unknown,
        Structure,
        Union,
        Enum,
        TypeAlias,
        Function,
        Method,
        Global,
        Local,
        Parameter,
        Field,
        Enumerator,
        Constant,
        Label
    };
    std::string name;
    std::string qualified;
    std::string type; // Empty for a label and for a C type that HUC cannot express.
    Span declaration;
    Span definition;
    Kind kind = Kind::Unknown;
    Span occurrence;
    bool is_declaration = false;
    // Decimal text preserves the full range of signed and unsigned enums.
    std::optional<std::string> constant_value;
    Span original; // First enumerator of this value, including for aliases.
};

struct TypeLayout {
    enum class Kind { Scalar, Pointer, Function, Array, Structure, Union, Enum };
    struct Field {
        SymbolInfo symbol;
        uint64_t bit_offset;
        unsigned alignment;
        std::optional<unsigned> bit_width;
    };
    std::string name;
    Kind kind;
    uint64_t size;      // Target bytes, including padding.
    unsigned alignment; // Target bytes.
    Span declaration;
    std::vector<Field> fields;           // Includes inherited fields, with offsets from this type.
    std::string representation;          // Closed enum's scalar type.
    std::vector<SymbolInfo> enumerators; // In declaration order, including aliases.
};

// Source positions on the checked graph, before LLVM optimization.
// Block IDs and FileIds belong only to this result and its snapshot.
struct ControlFlow {
    using BlockId = Id<struct FlowBlockTag>;
    struct Block {
        enum class Exit { Jump, Branch, Switch, Return, Unreachable };
        Exit exit;
        bool reachable;
        Span terminator;
        std::vector<Span> operations;
        std::vector<BlockId> successors; // One per arm. No implicit unmatched edge.
    };
    SymbolInfo function;
    Table<BlockId, Block> blocks; // Entry is block zero.
};

struct DependencyGraph {
    struct Import {
        std::string module;
        std::string alias;
        bool reexport;
        Span site;
    };
    struct Module {
        std::string name;
        FileId source;
        std::vector<Import> imports;
        std::string digest;
    };
    struct Input {
        std::string module;
        std::filesystem::path path;
        std::string digest;
    };
    std::vector<Module> modules; // Dependencies precede importers.
    std::vector<Input> c_files;  // Headers and #embed inputs.
};

// A revision owns all the buffers behind these positions. IDs from two
// different revisions are intentionally never used for cross-file identity.
class Analysis {
  public:
    struct State;
    explicit Analysis(std::shared_ptr<const State>);
    uint64_t revision() const;
    const Sources &sources() const;
    const std::vector<Diagnostic> &diagnostics() const;
    const DependencyGraph &dependencies() const;
    bool is_input(const std::filesystem::path &) const;
    bool succeeded() const;
    bool cancelled() const;
    std::optional<SymbolInfo> symbol_at(FileId, uint32_t offset) const;
    std::vector<Span> references(FileId, uint32_t offset) const;
    // Source order. Forward declarations and definitions retain their own spans.
    std::vector<SymbolInfo> declarations(FileId) const;
    std::optional<TypeLayout> layout_at(FileId, uint32_t offset) const;
    // Query anywhere in a function body. Absent if lowering did not succeed.
    std::optional<ControlFlow> control_flow_at(FileId, uint32_t offset) const;
    std::optional<std::string> type_at(FileId, uint32_t offset) const;
    std::string syntax_dump() const;
    std::string hir_dump() const;
    std::string mir_dump() const;

  private:
    std::shared_ptr<const State> state_;
};

// No code generation, output directory or mutable global workspace required.
[[nodiscard]] Analysis huc0_analyze(const AnalysisRequest &);
} // namespace huc

#pragma once
#include "huc/analysis/Analysis.h"
#include "huc/common/Artifact.h"
#include <functional>

namespace huc {
// All source spans here belong to one HUC1 revision. Generated coordinates
// are byte offsets in its HUC0 text, never offsets into an editor buffer.
struct PrintedRange {
    uint32_t begin, end;
    Span source;
    OriginId origin;
    bool implicit = false;
};

using StageSymbolId = Id<struct StageSymbolTag>;
struct StageSymbol {
    enum class Kind {
        Module,
        Type,
        Function,
        Builder,
        Global,
        Binder,
        CompilerVariable,
        Parameter,
        Capture
    };
    Kind kind;
    std::string name;
    std::string type;
    Span declaration;
    std::vector<Span> uses;
    std::string qualified;
    OriginId origin;
    Span definition;
};

// Values own their inspection data, including the target layout. A
// debugger may keep a value when the compiler continues or closes.
struct CompilerVariable {
    enum class Kind { Value, Type, Expression, Name, Code, Block, List, Inactive };
    std::string name;
    std::string type;
    std::string value; // Display only. Execution never reads the display string.
    Span declaration;
    bool writable = false;
    StageSymbolId symbol;
    Kind kind = Kind::Value;
    std::optional<uint64_t> bits;
    uint64_t child_count = 0;
    uint64_t object = 0; // Distinguishes executions of the same declaration.
    std::optional<CompilerVariable> child(uint64_t index) const;
    struct Data;
    std::shared_ptr<const Data> data;
};

using CompilerFrameId = Id<struct CompilerFrameTag>;
struct CompilerFrame {
    enum class Kind { Module, Preparation, Evaluation, Builder };
    Kind kind;
    std::string name;
    Span call;
    std::vector<CompilerVariable> variables;
    CompilerFrameId id;
    Span definition;
    OriginId origin;
};

// The origin of a request refers to both the primary declaration and
// the selected definition. Arguments follow the primary binder order,
// with individual entries of a list named and indexed separately.
struct SpecializationInfo {
    StageSymbolId family, selected;
    std::string name;
    std::vector<CompilerVariable> arguments;
    std::map<std::string, bool, std::less<>> permissions;
};
using Specializations = std::map<OriginId, SpecializationInfo>;

struct PendingDefinition {
    std::string name;
    Span declaration;
    Span request;
};
struct CompilerStateView {
    uint64_t revision;
    std::string_view module;
    uint64_t instructions;
    uint64_t allocated_bytes;
    std::span<const PendingDefinition> pending;
    const Table<StageSymbolId, StageSymbol> &symbols;
    const Specializations &specializations;
};

// A synchronous stop. The callback may inspect the state or block until a
// debugger continues the session. Views are valid for the callback only.
// Runtime locals of a body being printed never appear as live values.
struct StageStop {
    enum class Kind {
        Enter,
        Prepare,
        Bind,
        Assign,
        Statement,
        Return,
        Insert,
        Print,
        Leave,
        Error
    };
    Kind kind;
    Span site;
    const Sources &sources;
    std::span<const CompilerFrame> frames;
    std::span<const CompilerVariable> globals;
    std::string_view printed;
    CompilerStateView state;
    uint64_t sequence;
    OriginId origin;
    std::span<const PrintedRange> ranges;
};

struct PhaseLimits {
    uint64_t instructions = 1'000'000;
    uint64_t generated_bytes = 64u << 20;
    unsigned specialization_depth = 128;
    uint64_t storage_bytes = 64u << 20;
};

struct Huc1ExpandRequest : AnalysisRequest {
    // Empty for editor requests. The result always owns the generated text.
    std::filesystem::path output_directory;
    bool write_source_maps = true;
    PhaseLimits limits;
    std::function<void(const StageStop &)> observe;
};

class Huc1ExpandResult {
  public:
    struct State;
    explicit Huc1ExpandResult(std::shared_ptr<const State>);
    bool succeeded() const;
    bool cancelled() const;
    uint64_t revision() const;
    const Sources &sources() const;
    const DependencyGraph &dependencies() const;
    const std::vector<Diagnostic> &diagnostics() const;
    const std::vector<Artifact> &artifacts() const;
    std::optional<std::filesystem::path> find(ArtifactKind) const;
    bool is_input(const std::filesystem::path &) const;

    std::string_view output() const;
    std::span<const PrintedRange> ranges() const;
    const PrintedRange *origin_at(uint32_t printed_offset) const;
    std::vector<PrintedRange> expansions_at(FileId, uint32_t offset) const;
    // The ordinary analysis of the printed text, with its own file IDs.
    const Analysis *generated() const;
    const Table<StageSymbolId, StageSymbol> &symbols() const;
    // Use Sources::trace on any printed origin to find its requests.
    const Specializations &specializations() const;
    std::vector<StageSymbolId> stage_symbols_at(FileId, uint32_t offset) const;
    std::vector<SymbolInfo> symbols_at(FileId, uint32_t offset) const;
    std::vector<std::string> types_at(FileId, uint32_t offset) const;
    std::vector<TypeLayout> layouts_at(FileId, uint32_t offset) const;
    std::vector<ControlFlow> control_flow_at(FileId, uint32_t offset) const;
    std::vector<Span> references(FileId, uint32_t offset) const;
    std::span<const CompilerVariable> globals() const;

  private:
    std::shared_ptr<const State> state_;
};

[[nodiscard]] Huc1ExpandResult huc1_expand(const Huc1ExpandRequest &);
} // namespace huc

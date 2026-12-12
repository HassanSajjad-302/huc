#pragma once
#include "huc/common/Options.h"

namespace huc {
struct SymbolInfo {
    std::string name;
    std::string qualified;
    std::string type;
    Span declaration;
    Span definition;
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

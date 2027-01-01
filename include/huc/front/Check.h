#pragma once
#include "huc/front/Program.h"
#include <functional>

namespace huc::front {
// Private preparations use the same checker and MIR pipeline as programs.
// Only the complete, printed program can cross the boundary to HUC0.
struct CheckOptions {
    syntax::Language language = syntax::Language::Huc0;
    bool partial = false; // Accept forwards during a nested preparation.
    void (*complete_structure)(Program &, DeclId, TypeId) = nullptr;
    const foreign::Record *units =
        nullptr; // Source directories and import edges before flattening.
    // A deferred operation can have a different C completeness context
    // from the lexical C lookup boundary. Identity is still shared.
    std::function<std::optional<bool>(TypeId, Span)> complete;
    // Selecting a family reserves only the type. A use that needs the
    // definition asks its owner for the fields and method declarations.
    std::function<void(TypeId, Span)> prepare;
};
// Selection feeds one declaration at a time. A checked declaration's
// references remain bound even as later items extend the same namespace.
class Checker;
class Preparation {
  public:
    Preparation(Program &, Sources &, Diagnostics &, foreign::Session &, const AnalysisRequest &,
                CheckOptions);
    ~Preparation();
    void check(DeclId, ModuleId, std::string_view, foreign::Position, bool external_storage = false,
               SymbolId activation = {}, bool allow_wait = false);
    std::span<const TypeId> waiting_for(DeclId) const;
    TypeId resolve(syntax::TypeId, ModuleId, std::string_view, foreign::Position);
    // Rank a literal expression without assigning it one candidate's type.
    int rank(ExprId, TypeId, ModuleId, std::string_view, foreign::Position);
    void finish();

  private:
    void begin(ModuleId, std::string_view, foreign::Position);
    std::unique_ptr<Checker> checker_;
};
// Loads a translation unit into an empty program. Invalid input still produces
// a partial tree and a reference index for diagnostics and editor queries.
void check(Program &, Sources &, Diagnostics &, foreign::Session &, const AnalysisRequest &,
           CheckOptions = {});
} // namespace huc::front

#pragma once

#include "huc/clang/Interop.h"
#include "huc/front/Syntax.h"
#include <map>
#include <set>

namespace huc::front {

struct Import {
    ModuleId module;
    Span site;
    std::string alias;
    bool reexport = false;
};

// A module owns its import environment. IDs are local to the current graph.
// Records on disk identify another module by its canonical name, never by ID.
struct Module {
    std::string name;
    syntax::File syntax;
    bool loading = true;
    std::vector<Import> imports;
    std::set<std::string> visible;
    std::map<std::string, std::string, std::less<>> aliases;
    foreign::UnitId c_unit;
};

struct Graph {
    Table<ModuleId, Module> modules;
    std::map<std::string, ModuleId, std::less<>> names;
    std::vector<ModuleId> order;
    ModuleId root;
    std::string root_name;
};

Graph load_modules(syntax::Tree &, Sources &, Diagnostics &, const AnalysisRequest &,
                   syntax::Language = syntax::Language::Huc0);
} // namespace huc::front

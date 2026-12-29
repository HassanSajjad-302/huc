#include "analysis/Session.h"
#include <algorithm>

namespace huc {
void Analysis::State::index(const AnalysisRequest &request, const foreign::Session &foreign) {
    for (auto id : program.graph.order) {
        poll(request.cancellation);
        auto &m = program.graph.modules[id];
        auto &out = dependencies.modules.emplace_back(DependencyGraph::Module{m.name, m.syntax.id});
        out.digest = foreign::Session::digest(*sources[m.syntax.id].buffer);
        for (auto &dep : m.imports)
            out.imports.push_back(
                {program.graph.modules[dep.module].name, dep.alias, dep.reexport, dep.site});
    }
    for (uint32_t i = 0; i < foreign.unit_count(); ++i) {
        auto &c = foreign.dependencies(foreign::UnitId{i});
        for (auto &file : c.files)
            dependencies.c_files.push_back({c.module, file.path, file.digest});
    }

    // Build only once, before publication. Queries hold a const snapshot
    // with no back pointers into the Clang session or the editor.
    uses.resize(program.symbols.size());
    for (auto &ref : program.references) {
        if (!ref.span || !ref.symbol || program.symbols[ref.symbol].name == "_")
            continue;
        names.try_emplace(ref.span, Occurrence{ref.symbol, program.symbols[ref.symbol].type,
                                               ref.span, ref.declaration});
    }
    for (auto &[span, entry] : names)
        uses.at(entry.symbol.index).push_back(span);
    for (uint32_t i = 0; i < program.exprs.size(); ++i) {
        auto &value = program.exprs[i];
        if (!value.checked)
            continue;
        auto &expr = program.tree.exprs[syntax::ExprId{i}];
        // An exact integer beyond every runtime type has no type of its
        // own. Keep that span so a query cannot inherit the enclosing bool.
        if (value.type != front::error_type)
            types.add(expr.span, value.type);
        // A method use can carry a derived receiver or a virtual slot.
        // Navigation still points to the original declaration.
        if (value.op == front::Op::Function && value.type != front::error_type &&
            !expr.path.parts.empty()) {
            auto it = names.find(expr.path.parts.back().span);
            if (it != names.end() && it->second.symbol == value.symbol)
                it->second.type = value.type;
        }
    }
    for (uint32_t i = 0; i < program.type_refs.size(); ++i)
        if (auto type = program.type_refs[i]; type && type != front::error_type)
            types.add(program.tree.types[syntax::TypeId{i}].span, type);
    types.finish(request.cancellation);
}

const Analysis::State::Occurrence *Analysis::State::resolve(FileId file, uint32_t offset) const {
    if (cancelled)
        return nullptr;
    auto after = names.upper_bound({file, offset, UINT32_MAX});
    if (after == names.begin())
        return nullptr;
    auto &[span, entry] = *std::prev(after);
    return (span.file == file && offset < span.end) ? &entry : nullptr;
}
front::TypeId Analysis::State::type_at(FileId file, uint32_t offset) const {
    if (cancelled)
        return {};
    if (auto *entry = resolve(file, offset)) {
        if (program.symbols[entry->symbol].kind == front::SymbolKind::Label ||
            entry->type == front::error_type)
            return {};
        return entry->type;
    }
    return types.innermost(file, offset).value_or(front::TypeId{});
}
std::optional<SymbolInfo> Analysis::symbol_at(FileId file, uint32_t offset) const {
    if (auto *entry = state_->resolve(file, offset))
        return state_->describe(*entry);
    return {};
}
std::vector<SymbolInfo> Analysis::declarations(FileId file) const {
    if (cancelled())
        return {};
    std::vector<SymbolInfo> result;
    for (auto it = state_->names.lower_bound({file, 0, 0});
         it != state_->names.end() && it->first.file == file; ++it)
        if (it->second.declaration)
            result.push_back(state_->describe(it->second));
    return result;
}
std::vector<Span> Analysis::references(FileId id, uint32_t offset) const {
    if (auto *entry = state_->resolve(id, offset))
        return state_->uses[entry->symbol.index];
    return {};
}
std::optional<std::string> Analysis::type_at(FileId id, uint32_t offset) const {
    if (auto type = state_->type_at(id, offset))
        return state_->program.types[type].name;
    return {};
}
} // namespace huc

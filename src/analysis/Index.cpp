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
        if (!ref.span || !ref.symbol)
            continue;
        names.try_emplace(ref.span, Occurrence{ref.symbol, program.symbols[ref.symbol].type});
    }
    for (auto &[span, entry] : names)
        uses.at(entry.symbol.index).push_back(span);
    auto add = [&](Span span, front::TypeId type) {
        if (span && type && type != front::error_type)
            types[span.file].push_back({span, type});
    };
    for (uint32_t i = 0; i < program.exprs.size(); ++i) {
        auto &value = program.exprs[i];
        if (!value.checked)
            continue;
        auto &expr = program.tree.exprs[syntax::ExprId{i}];
        add(expr.span, value.type);
        // A method use can carry a derived receiver or a virtual slot.
        // Navigation still points to the original declaration.
        if (value.op == front::Op::Function && !expr.path.parts.empty()) {
            auto it = names.find(expr.path.parts.back().span);
            if (it != names.end() && it->second.symbol == value.symbol)
                it->second.type = value.type;
        }
    }
    for (uint32_t i = 0; i < program.type_refs.size(); ++i)
        add(program.tree.types[syntax::TypeId{i}].span, program.type_refs[i]);
    for (auto &[file, spans] : types) {
        poll(request.cancellation);
        std::sort(spans.begin(), spans.end(), [](auto &x, auto &y) {
            return x.span.begin == y.span.begin ? x.span.end > y.span.end
                                                : x.span.begin < y.span.begin;
        });
        uint32_t extent = 0;
        for (auto &s : spans)
            s.prefix_end = extent = std::max(extent, s.span.end);
    }
}

const Analysis::State::Occurrence *Analysis::State::resolve(FileId file, uint32_t offset) const {
    auto after = names.upper_bound({file, offset, UINT32_MAX});
    if (after == names.begin())
        return nullptr;
    auto &[span, entry] = *std::prev(after);
    return (span.file == file && offset < span.end) ? &entry : nullptr;
}
std::optional<SymbolInfo> Analysis::symbol_at(FileId file, uint32_t offset) const {
    auto *entry = state_->resolve(file, offset);
    if (!entry)
        return {};
    auto &p = state_->program;
    auto &s = p.symbols[entry->symbol];
    auto definition = s.definition ? p.tree.decls[s.definition].name.span : s.span;
    return SymbolInfo{s.name, s.qualified, p.types[entry->type].name, s.span, definition};
}
std::vector<Span> Analysis::references(FileId id, uint32_t offset) const {
    if (auto *entry = state_->resolve(id, offset))
        return state_->uses[entry->symbol.index];
    return {};
}
std::optional<std::string> Analysis::type_at(FileId id, uint32_t offset) const {
    auto &p = state_->program;
    if (auto *entry = state_->resolve(id, offset))
        return p.types[entry->type].name;
    auto it = state_->types.find(id);
    if (it == state_->types.end())
        return {};
    auto &spans = it->second;
    auto after = std::upper_bound(
        spans.begin(), spans.end(), offset,
        [](uint32_t pos, const State::TypedSpan &s) { return pos < s.span.begin; });
    // AST ranges are nested or disjoint. The first containing range in
    // this order is the innermost one. prefix_end skips earlier subtrees.
    while (after != spans.begin()) {
        auto &item = *--after;
        if (item.prefix_end <= offset)
            break;
        if (offset < item.span.end)
            return p.types[item.type].name;
    }
    return {};
}
} // namespace huc

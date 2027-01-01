#include "common/SpanIndex.h"
#include "huc1/Snapshot.h"
#include <algorithm>
#include <set>

namespace huc {
Huc1ExpandResult::Huc1ExpandResult(std::shared_ptr<const State> s) : state_(std::move(s)) {
}
bool Huc1ExpandResult::succeeded() const {
    return !cancelled() && !state_->diagnostics.failed();
}
bool Huc1ExpandResult::cancelled() const {
    return state_->cancelled;
}
uint64_t Huc1ExpandResult::revision() const {
    return state_->revision;
}
const Sources &Huc1ExpandResult::sources() const {
    return state_->sources;
}
const DependencyGraph &Huc1ExpandResult::dependencies() const {
    return state_->dependencies;
}
const std::vector<Diagnostic> &Huc1ExpandResult::diagnostics() const {
    return state_->diagnostics.all();
}
const std::vector<Artifact> &Huc1ExpandResult::artifacts() const {
    return state_->artifacts;
}
std::optional<std::filesystem::path> Huc1ExpandResult::find(ArtifactKind kind) const {
    for (auto &item : artifacts())
        if (item.kind == kind)
            return item.path;
    return {};
}
bool Huc1ExpandResult::is_input(const std::filesystem::path &path) const {
    return sources().find(path).has_value() ||
           (generated() && generated()->is_input(path) && !generated()->sources().find(path));
}
std::string_view Huc1ExpandResult::output() const {
    return state_->output.bytes;
}
std::span<const PrintedRange> Huc1ExpandResult::ranges() const {
    return state_->output.ranges;
}
const PrintedRange *Huc1ExpandResult::origin_at(uint32_t pos) const {
    return state_->output.lookup(pos);
}
const Analysis *Huc1ExpandResult::generated() const {
    return state_->generated ? &*state_->generated : nullptr;
}
const Table<StageSymbolId, StageSymbol> &Huc1ExpandResult::symbols() const {
    return state_->symbols;
}
const Specializations &Huc1ExpandResult::specializations() const {
    return state_->specializations;
}
std::span<const CompilerVariable> Huc1ExpandResult::globals() const {
    return state_->globals;
}

std::string Huc1ExpandResult::State::present(std::string text) const {
    size_t i = 0;
    while ((i = text.find("__huc_", i)) != text.npos) {
        auto end = text.find_first_not_of(
            "_0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ", i);
        if (end == text.npos)
            end = text.size();
        auto raw = text.substr(i, end - i);
        auto it = display_names.find(raw);
        if (it == display_names.end()) {
            i = end;
            continue;
        }
        auto value = it->second;
        // Arguments in angles can have paths of their own.
        auto ns = value.rfind("::", value.find('<'));
        // A module or type in front already says where the name belongs.
        if (ns != value.npos && i >= 2 && text.compare(i - 2, 2, "::") == 0)
            value.erase(0, ns + 2);
        text.replace(i, end - i, value);
        i += value.size();
    }
    return text;
}

// The reverse index is built only for clients that ask a source query.
// A point can map to many specializations or loop rounds. Store overlaps,
// not one arbitrary winner, and keep generation order in the answer.
struct Huc1ExpandResult::State::Index {
    struct Range {
        enum Kind { Direct, Origin, Symbol } kind;
        uint32_t index;
    };
    SpanIndex<Range> files;
    explicit Index(const State &s) {
        auto add = [&](Span at, Range::Kind k, uint32_t i) { files.add(at, {k, i}); };
        uint32_t number = 0;
        for (auto &r : s.output.ranges) {
            add(r.source, r.implicit ? Range::Origin : Range::Direct, number);
            for (auto id : s.sources.trace(r.origin))
                add(s.sources.origins[id].site, Range::Origin, number);
            ++number;
        }
        number = 0;
        for (auto &symbol : s.symbols) {
            add(symbol.declaration, Range::Symbol, number);
            if (symbol.definition)
                add(symbol.definition, Range::Symbol, number);
            for (auto use : symbol.uses)
                add(use, Range::Symbol, number);
            ++number;
        }
        files.finish();
    }
    std::vector<uint32_t> lookup(FileId file, uint32_t pos, bool symbols,
                                 bool origins = false) const {
        std::vector<uint32_t> hits;
        if (pos != UINT32_MAX)
            files.overlapping({file, pos, pos + 1}, [&](Range entry) {
                if ((entry.kind == Range::Symbol) == symbols &&
                    (origins || entry.kind != Range::Origin))
                    hits.push_back(entry.index);
                return true;
            });
        std::sort(hits.begin(), hits.end());
        hits.erase(std::unique(hits.begin(), hits.end()), hits.end());
        return hits;
    }
};
const Huc1ExpandResult::State::Index &Huc1ExpandResult::State::queries() const {
    std::call_once(build, [&] { index = std::make_shared<Index>(*this); });
    return *index;
}

namespace {
bool covers(Span s, FileId file, uint32_t pos) {
    return s.file == file && s.begin <= pos && pos < s.end;
}
void project(const Huc1ExpandResult::State &s, SymbolInfo &sym) {
    auto origin = [&](Span where) { return s.output.map(where).source; };
    sym.declaration = origin(sym.declaration);
    sym.definition = origin(sym.definition);
    sym.occurrence = origin(sym.occurrence);
    sym.original = origin(sym.original);
    sym.type = s.present(std::move(sym.type));
    sym.qualified = s.present(std::move(sym.qualified));
    if (sym.name.starts_with("__huc_") && sym.declaration)
        sym.name = s.sources.text(sym.declaration);
}
SymbolInfo::Kind kind(StageSymbol::Kind k) {
    using A = StageSymbol::Kind;
    using B = SymbolInfo::Kind;
    switch (k) {
    case A::Global:
        return B::Global;
    case A::Builder:
    case A::Function:
        return B::Function;
    case A::CompilerVariable:
        return B::Local;
    case A::Type:
        return B::Structure;
    case A::Binder:
    case A::Capture:
    case A::Parameter:
        return B::Parameter;
    case A::Module:
        return B::Unknown;
    }
    return B::Unknown;
}
} // namespace

std::vector<PrintedRange> Huc1ExpandResult::expansions_at(FileId file, uint32_t pos) const {
    std::vector<PrintedRange> matches;
    for (auto i : state_->queries().lookup(file, pos, false, true))
        matches.push_back(ranges()[i]);
    return matches;
}
std::vector<StageSymbolId> Huc1ExpandResult::stage_symbols_at(FileId file, uint32_t pos) const {
    std::vector<StageSymbolId> hits;
    for (auto i : state_->queries().lookup(file, pos, true))
        hits.push_back(StageSymbolId{i});
    return hits;
}
std::vector<SymbolInfo> Huc1ExpandResult::symbols_at(FileId file, uint32_t pos) const {
    std::vector<SymbolInfo> hits;
    std::set<std::pair<Span, std::string>> seen;
    if (generated())
        for (auto i : state_->queries().lookup(file, pos, false)) {
            auto &r = ranges()[i];
            auto sym = generated()->symbol_at(state_->generated_file, r.begin);
            if (!sym)
                continue;
            project(*state_, *sym);
            if (!covers(sym->occurrence, file, pos))
                continue;
            if (seen.emplace(sym->declaration, sym->qualified).second)
                hits.push_back(std::move(*sym));
        }
    for (auto id : stage_symbols_at(file, pos)) {
        auto &s = symbols()[id];
        if (std::any_of(hits.begin(), hits.end(), [&](auto &old) {
                return old.declaration == s.declaration && (s.type.empty() || old.type == s.type);
            }))
            continue;
        SymbolInfo sym;
        sym.kind = kind(s.kind);
        sym.name = s.name;
        sym.qualified = state_->present(s.qualified);
        sym.type = state_->present(s.type);
        sym.declaration = s.declaration;
        sym.definition = s.definition ? s.definition : s.declaration;
        sym.occurrence = s.declaration;
        sym.is_declaration = covers(s.declaration, file, pos);
        for (auto use : s.uses)
            if (covers(use, file, pos))
                sym.occurrence = use;
        hits.push_back(std::move(sym));
    }
    return hits;
}

std::vector<Span> Huc1ExpandResult::references(FileId file, uint32_t pos) const {
    std::set<Span> hits;
    // A shared declaration owns all its concrete versions. Starting from
    // any one call must yield the same references as the source header.
    std::set<std::pair<FileId, uint32_t>> visited;
    std::vector<std::pair<FileId, uint32_t>> pending{{file, pos}};
    while (!pending.empty()) {
        auto [file, pos] = pending.back();
        pending.pop_back();
        if (!visited.emplace(file, pos).second)
            continue;
        for (auto id : stage_symbols_at(file, pos)) {
            auto &s = symbols()[id];
            hits.insert(s.declaration);
            pending.emplace_back(s.declaration.file, s.declaration.begin);
            if (s.definition)
                hits.insert(s.definition);
            for (auto use : s.uses)
                if (use && sources().text(use) == sources().text(s.declaration))
                    hits.insert(use);
        }
        if (generated())
            for (auto i : state_->queries().lookup(file, pos, false)) {
                auto &r = ranges()[i];
                auto symbol = generated()->symbol_at(state_->generated_file, r.begin);
                if (!symbol)
                    continue;
                auto word = state_->output.map(symbol->occurrence).source;
                if (!covers(word, file, pos))
                    continue;
                auto declaration = state_->output.map(symbol->declaration).source;
                if (!declaration || sources().text(word) != sources().text(declaration))
                    continue;
                pending.emplace_back(declaration.file, declaration.begin);
                for (auto span : generated()->references(state_->generated_file, r.begin)) {
                    auto src = state_->output.map(span).source;
                    if (src && sources().text(src) == sources().text(word))
                        hits.insert(src);
                }
            }
    }
    return {hits.begin(), hits.end()};
}

std::vector<std::string> Huc1ExpandResult::types_at(FileId file, uint32_t pos) const {
    std::set<std::string> types;
    if (generated())
        for (auto i : state_->queries().lookup(file, pos, false))
            if (auto t = generated()->type_at(state_->generated_file, ranges()[i].begin))
                types.insert(state_->present(*t));
    for (auto id : stage_symbols_at(file, pos))
        if (!symbols()[id].type.empty())
            types.insert(state_->present(symbols()[id].type));
    return {types.begin(), types.end()};
}
std::vector<TypeLayout> Huc1ExpandResult::layouts_at(FileId file, uint32_t pos) const {
    std::set<std::string> seen;
    std::vector<TypeLayout> layouts;
    if (generated())
        for (auto i : state_->queries().lookup(file, pos, false)) {
            auto item = generated()->layout_at(state_->generated_file, ranges()[i].begin);
            if (!item || !seen.insert(item->name).second)
                continue;
            item->name = state_->present(std::move(item->name));
            item->declaration = state_->output.map(item->declaration).source;
            for (auto &f : item->fields)
                project(*state_, f.symbol);
            for (auto &e : item->enumerators)
                project(*state_, e);
            layouts.push_back(std::move(*item));
        }
    return layouts;
}
std::vector<ControlFlow> Huc1ExpandResult::control_flow_at(FileId file, uint32_t pos) const {
    std::set<std::string> seen;
    std::vector<ControlFlow> result;
    if (generated())
        for (auto i : state_->queries().lookup(file, pos, false)) {
            auto flow = generated()->control_flow_at(state_->generated_file, ranges()[i].begin);
            if (!flow || !seen.insert(flow->function.qualified).second)
                continue;
            project(*state_, flow->function);
            for (uint32_t n = 0; n < flow->blocks.size(); ++n) {
                auto &block = flow->blocks[ControlFlow::BlockId{n}];
                block.terminator = state_->output.map(block.terminator).source;
                for (auto &op : block.operations)
                    op = state_->output.map(op).source;
            }
            result.push_back(std::move(*flow));
        }
    return result;
}
} // namespace huc

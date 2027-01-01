#include "Standard.hpp"
#include "huc1/Session.h"
#include <algorithm>

namespace huc::stage {
namespace {
struct Loader {
    const Huc1ExpandRequest &request;
    Sources &sources;
    Diagnostics &d;
    DependencyGraph &dependencies;
    Inputs inputs;
    std::map<FileId, ModuleId> providers;
    std::vector<Path> roots;
    std::vector<std::pair<std::string, Span>> stack;

    FileId load(const Path &path, Span site) {
        std::string error;
        auto file = sources.load(path, error);
        if (!file)
            d.report(D::err_input, site, {path.string(), error});
        return file;
    }
    FileId resolve(const std::string &name, Span site) {
        if (name == "meta") {
            d.report(D::err_builtin_import, site, {name});
            return {};
        }
        if (name == "std") {
            if (auto i = inputs.names.find(name); i != inputs.names.end())
                return inputs.modules[i->second].file;
            return sources.add(HUC_STD_PATH, std::string(standard_library));
        }
        if (name.starts_with("std.") || name.starts_with("meta.")) {
            d.report(D::err_module_not_found, site, {name});
            return {};
        }
        auto relative = name;
        std::replace(relative.begin(), relative.end(), '.', '/');
        Path path, fallback;
        for (auto &root : roots) {
            auto candidate = Sources::normalize(root / (relative + ".huc1"));
            if (!sources.exists(candidate)) {
                if (sources.exists(root / (relative + ".huc0")))
                    fallback = root / (relative + ".huc0");
                continue;
            }
            if (!path.empty() && path != candidate) {
                d.report(D::err_module_identity, site, {name})
                    .explain(path.string() + " and " + candidate.string());
                return {};
            }
            path = candidate;
        }
        if (!path.empty())
            return load(path, site);
        if (auto it = inputs.names.find(name); it != inputs.names.end())
            return inputs.modules[it->second].file;
        if (fallback.empty())
            d.report(D::err_module_not_found, site, {name});
        else
            d.report(D::err_huc0_import, site, {name, relative + ".huc1", fallback.string()});
        return {};
    }

    std::string path(View v, size_t &pos, Span site) {
        std::string name;
        for (;;) {
            if (pos >= v.size() || v[pos].kind != Kind::Name || v[pos] == "_") {
                d.report(D::err_expected, pos < v.size() ? v[pos].site : site,
                         {"a module component", pos < v.size() ? v[pos].text : "end of file"});
                return {};
            }
            name += v[pos++].text;
            if (!at(v, pos, "."))
                break;
            name += '.';
            ++pos;
        }
        return name;
    }
    void expose(Module &m, ModuleId id, bool runtime) {
        auto &other = inputs.modules[id];
        auto [it, added] = m.visible.emplace(other.name, runtime);
        if (!added && (it->second || !runtime))
            return;
        it->second |= runtime;
        for (auto &edge : other.imports)
            if (edge.exported)
                expose(m, edge.module, runtime);
    }
    bool semi(View v, size_t &pos, Span site) {
        if (at(v, pos, ";")) {
            ++pos;
            return true;
        }
        d.report(D::err_expected, pos < v.size() ? v[pos].site : site,
                 {"';'", pos < v.size() ? v[pos].text : "end of file"});
        return false;
    }
    ModuleId visit(FileId file, std::string expected, Span site) {
        poll(request.cancellation);
        if (!file)
            return {};
        if (stack.size() >= 192) {
            d.report(D::err_nesting_limit, site, {"import", "192"});
            return {};
        }
        if (auto it = providers.find(file); it != providers.end()) {
            auto &m = inputs.modules[it->second];
            if (m.name != expected)
                d.report(D::err_module_identity, site, {expected});
            else if (m.loading) {
                auto &e = d.report(D::err_import_cycle, site, {expected});
                for (auto &[n, s] : stack)
                    if (s)
                        e.note(D::note_import, s, {n});
            }
            return m.id;
        }
        syntax::File lexed{file};
        syntax::lex(lexed, sources, d, request.cancellation, syntax::Language::Huc1);
        if (d.stopped())
            return {};
        Tokens words;
        for (auto &t : lexed.tokens) {
            if (t.kind == Kind::End)
                break;
            bool adjacent = !words.empty() && words.back().site.end == t.span.begin;
            words.push_back({std::string(t.text), t.span, {}, t.kind, adjacent});
        }
        View v = words;
        if (!at(v, 0, "module")) {
            d.report(D::err_module_header, {file, 0, 0}, {sources[file].logical_name});
            return {};
        }
        size_t pos = 1;
        auto name = path(v, pos, v[0].site);
        if (!semi(v, pos, v[0].site) || d.stopped())
            return {};
        bool stdlib = expected == "std";
        if (!stdlib && (v[1] == "meta" || v[1] == "std" || v[1] == "c")) {
            d.report(D::err_reserved_name, v[1].site, {v[1].text, "a module root"});
            return {};
        }
        if ((!expected.empty() && expected != name) || inputs.names.contains(name)) {
            d.report(D::err_module_identity, site ? site : v[1].site,
                     {expected.empty() ? name : expected})
                .explain("found module " + name);
            return {};
        }
        auto id = inputs.modules.add();
        auto &m = inputs.modules[id];
        m.id = id;
        m.file = file;
        m.name = name;
        m.standard = stdlib;
        append(m.header, v.first(pos));
        sources.set_module(file, name, ".huc1");
        m.visible.emplace(name, true);
        inputs.names.emplace(name, id);
        providers.emplace(file, id);
        stack.emplace_back(name, site);
        std::map<std::string, Span> seen;
        DependencyGraph::Module dependency{
            name, file, {}, foreign::Session::digest(*sources[file].buffer)};
        while (pos < v.size() && !d.stopped()) {
            bool pub = at(v, pos, "pub") && at(v, pos + 1, "import");
            if (pub)
                ++pos;
            if (!at(v, pos, "import") && !at(v, pos, "import1"))
                break;
            auto start = v[pos++];
            bool compiler = start == "import1";
            auto n = path(v, pos, start.site);
            if (d.stopped())
                return {};
            auto alias = v[pos - 1];
            if (at(v, pos, "as")) {
                ++pos;
                if (pos >= v.size() || v[pos].kind != Kind::Name) {
                    d.report(D::err_expected, start.site,
                             {"an import alias", pos < v.size() ? v[pos].text : "end of file"});
                    return {};
                }
                alias = v[pos++];
            }
            if (!semi(v, pos, start.site))
                return {};
            if (auto [it, ok] = seen.emplace(n, start.site); !ok) {
                d.report(D::err_duplicate_import, start.site, {n})
                    .note(D::note_import, it->second, {n});
                return {};
            }
            auto dep = visit(resolve(n, start.site), n, start.site);
            if (!dep || d.stopped())
                return {};
            if (alias != "_") {
                if (alias == "c" || (alias == "std" && n != "std") || alias == "meta" ||
                    m.aliases.contains(alias.text)) {
                    d.report(D::err_import_alias, alias.site,
                             {alias.text, m.aliases.contains(alias.text)
                                              ? inputs.modules[m.aliases.at(alias.text)].name
                                              : "a reserved module root"});
                    return {};
                }
                m.aliases.emplace(alias.text, dep);
            }
            m.imports.push_back({dep, alias.text, start.site, pub, compiler});
            dependency.imports.push_back({n, alias.text, pub});
            expose(m, dep, !compiler);
        }
        // Compiler string operations also return std types in code that
        // never spells a library name. Do not create an import edge.
        if (!stdlib && !inputs.names.contains("std")) {
            for (auto i = pos; i + 2 < words.size(); ++i) {
                bool view = at(v, i, "meta") && at(v, i + 1, "::") && at(v, i + 2, "expr");
                bool string = at(v, i, ".") && (at(v, i + 1, "str") || at(v, i + 1, "render")) &&
                              at(v, i + 2, "(");
                if (view || string) {
                    visit(resolve("std", v[0].site), "std", v[0].site);
                    break;
                }
            }
        }
        m.items.assign(words.begin() + pos, words.end());
        m.loading = false;
        inputs.order.push_back(id);
        stack.pop_back();
        dependencies.modules.push_back(std::move(dependency));
        return id;
    }
    void retain(ModuleId id) {
        auto &m = inputs.modules[id];
        if (m.runtime)
            return;
        m.runtime = true;
        for (auto &edge : m.imports)
            if (!edge.compiler_only)
                retain(edge.module);
    }
};
} // namespace
Inputs load(const Huc1ExpandRequest &request, Huc1ExpandResult::State &state) {
    Loader loader{request, state.sources, state.diagnostics, state.dependencies};
    loader.roots = request.import_roots;
    if (loader.roots.empty())
        loader.roots.push_back(Sources::normalize(request.root).parent_path());
    loader.inputs.root = loader.visit(loader.load(request.root, {}), {}, {});
    if (loader.inputs.root && !state.diagnostics.stopped())
        loader.retain(loader.inputs.root);
    return std::move(loader.inputs);
}
} // namespace huc::stage

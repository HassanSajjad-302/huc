#include "huc/front/Modules.h"
#include <algorithm>
#include <filesystem>
#include <set>

namespace huc::front {
namespace {
namespace fs = std::filesystem;
struct Loader {
    syntax::Tree &tree;
    Sources &sources;
    Diagnostics &diagnostics;
    const AnalysisRequest &request;
    Graph graph;
    std::vector<fs::path> roots;
    std::map<FileId, ModuleId> providers;
    std::vector<std::pair<std::string, Span>> stack;

    FileId resolve(const std::string &module, Span site) {
        auto relative = module;
        std::replace(relative.begin(), relative.end(), '.', '/');
        relative += ".huc0";
        fs::path found;
        for (auto &base : roots) {
            auto p = Sources::normalize(base / relative);
            if (!sources.exists(p))
                continue;
            if (!found.empty() && found != p) {
                diagnostics.report(D::err_module_identity, site, {module})
                    .explain(found.string() + " and " + p.string());
                return {};
            }
            found = p;
        }
        if (found.empty()) {
            // A root may be named differently on disk.
            if (auto it = graph.names.find(module); it != graph.names.end())
                return graph.modules[it->second].syntax.id;
            diagnostics.report(D::err_module_not_found, site, {module});
            return {};
        }
        std::string err;
        auto file = sources.load(found, err);
        if (!file)
            diagnostics.report(D::err_input, site, {found.string(), err});
        return file;
    }

    void expose(Module &out, ModuleId id) {
        auto &m = graph.modules[id];
        if (!out.visible.insert(m.name).second)
            return;
        for (auto &child : m.imports)
            if (child.reexport)
                expose(out, child.module);
    }

    ModuleId visit(FileId file, const std::string &expected, Span site, bool root = false) {
        poll(request.cancellation);
        if (stack.size() >= 192) {
            diagnostics.report(D::err_nesting_limit, site, {"import", "192"});
            return {};
        }
        if (auto it = providers.find(file); it != providers.end()) {
            auto &prev = graph.modules[it->second];
            if (expected != prev.name) {
                diagnostics.report(D::err_module_identity, site, {expected});
                return {};
            }
            if (prev.state == Module::Loading) {
                auto &d = diagnostics.report(D::err_import_cycle, site, {expected});
                for (auto &[name, location] : stack)
                    if (location)
                        d.note(D::note_import, location, {name});
                return {};
            }
            if (prev.state == Module::Failed) {
                diagnostics.report(D::err_dependency_failed, site, {expected});
                return {};
            }
            return it->second;
        }
        auto errors = diagnostics.error_count();
        auto f = syntax::parse(tree, file, sources, diagnostics, syntax::Language::Huc0,
                               request.cancellation);
        auto name = f.module;
        if (name.empty())
            return {};
        if ((!root && expected != name) || graph.names.contains(name)) {
            diagnostics.report(D::err_module_identity, site, {expected})
                .explain("found module " + name);
            return {};
        }
        ModuleId id = graph.modules.add({name, std::move(f)});
        auto &m = graph.modules[id];
        graph.names.emplace(name, id);
        providers.emplace(file, id);
        m.visible.insert(name);
        if (root) {
            graph.root = id;
            graph.root_name = name;
        }
        stack.emplace_back(name, site);
        std::map<std::string, Span> seen;
        for (auto item : m.syntax.items) {
            auto &decl = tree.decls[item];
            if (decl.kind == syntax::Decl::Module) {
                if (!root && decl.path.str(".") != name)
                    diagnostics.report(D::err_module_section, decl.span,
                                       {name, decl.path.str(".")});
                continue;
            }
            if (decl.kind != syntax::Decl::Import)
                continue;
            auto target = decl.path.str(".");
            auto [it, added] = seen.emplace(target, decl.span);
            if (!added) {
                diagnostics.report(D::err_duplicate_import, decl.span, {target})
                    .note(D::note_import, it->second, {target});
                continue;
            }
            auto file_id = resolve(target, decl.span);
            if (!file_id)
                continue;
            auto imported = visit(file_id, target, decl.span);
            if (!imported)
                continue;
            std::string alias = decl.alias ? decl.alias.text : decl.path.parts.back().text;
            if (alias == "c") {
                diagnostics.report(D::err_import_alias, decl.span, {"c", "the C namespace"});
            } else if (alias != "_") {
                auto [before, unique] = m.aliases.emplace(alias, target);
                if (!unique)
                    diagnostics.report(D::err_import_alias, decl.span, {alias, before->second});
            }
            m.imports.push_back({imported, decl.span, alias, decl.published});
            expose(m, imported);
        }
        stack.pop_back();
        m.state = errors == diagnostics.error_count() ? Module::Loaded : Module::Failed;
        graph.order.push_back(id);
        return id;
    }
};
} // namespace

Graph load_modules(syntax::Tree &tree, Sources &sources, Diagnostics &d,
                   const AnalysisRequest &req) {
    std::string error;
    auto root = sources.load(req.root, error);
    if (!root) {
        d.report(D::err_input, {}, {req.root.string(), error});
        return {};
    }
    Loader loader{tree, sources, d, req};
    loader.roots = req.import_roots;
    if (loader.roots.empty())
        loader.roots.push_back(sources[root].path.parent_path());
    loader.visit(root, {}, {}, true);
    return std::move(loader.graph);
}
} // namespace huc::front

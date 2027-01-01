#include "huc1/Workspace.h"

namespace huc::stage {
// std is a compiler-owned input. Index its deferred headers once. Keep
// concrete declarations out of the program until a reference needs them.
void Session::index_library(Module &module) {
    index(module);
    Context ctx{module.id};
    View rest = module.items;
    while (!rest.empty() && !diag.stopped()) {
        auto size = next_item(rest);
        auto v = rest.first(size);
        rest = rest.subspan(size);
        if (v[0] == "extern") {
            library[""].push_back(v);
            continue;
        }
        auto keyword = at(v, 0, "pub") ? 1u : 0u;
        auto head = keyword + 1;
        if (at(v, head, "["))
            head = matching(v, head) + 1;
        if (head >= v.size()) {
            expected(v[0].site, "a library declaration");
            return;
        }
        auto &token = v[head];
        module.declarations[token.text] = keyword != 0;
        if (at(v, head + 1, "<") || at(v, keyword, "fn1")) {
            Tokens none;
            define(v, ctx, head, none);
        } else
            library[token.text].push_back(v);
    }
}

// A generic destructor may be the only place that names C in std.
void Session::library_unit(Module &m) {
    if (library_emitted)
        return;
    library_emitted = true;
    units.units.insert(units.units.begin(),
                       foreign::Dependency{m.name, sources[m.file].path.parent_path()});
    for (auto block : library.at(""))
        emit(block, m.id);
    workspace->sync();
}

void Session::demand(const Reference &ref, Context &caller, Span site) {
    auto &m = inputs.modules[ref.module];
    auto name = ref.key.substr(5);
    auto it = library.find(name);
    if (it == library.end() || supplied.contains(name))
        return;
    auto &visible = inputs.modules[caller.source()].visible;
    if (caller.module != m.id && !visible.contains(m.name)) {
        diag.report(D::err_module_hidden, site, {m.name});
        return;
    }
    if (!caller.evaluating && !caller.compiler_body && !caller.operand && caller.module != m.id &&
        !visible.at(m.name)) {
        diag.report(D::err_phase_import, site, {m.name, "program code"});
        return;
    }
    supplied.insert(name);
    library_unit(m);
    Context ctx{m.id};
    for (auto decl : it->second) {
        Tokens body;
        item(decl, ctx, body);
        if (diag.stopped())
            return;
        if (!body.empty()) {
            emit(body, m.id);
            workspace->sync();
        }
    }
}
} // namespace huc::stage

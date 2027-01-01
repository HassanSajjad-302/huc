#include "huc1/Workspace.h"
#include <algorithm>

namespace huc::stage {
// A pointer, alias or angle argument can name a specialization without
// executing any of its items. Bind by position so that a later definition
// can use other binder names than its forward declaration.
void Session::select_record(const Definition &def, const Instance &inst, const Context &ctx) {
    Tokens header = def.prefix;
    header.push_back(def.name.spell(inst.name));
    header.back().origin = ctx.origin;
    workspace->reserve(def.module, header, header.size() - 1);
    if (diag.stopped())
        return;
    auto &p = workspace->program;
    auto symbol = p.registry.at(inputs.modules[def.module].name + "::" + inst.name);
    SelectedRecord choice{&def, ctx};
    for (auto &binder : def.binders)
        choice.binders.push_back(ctx.names.binding(binder.name.text));
    selected_records.emplace(p.symbols[symbol].type, std::move(choice));
}

void Session::prepare_record(front::TypeId id, Span site) {
    auto saved = selected_records.extract(id);
    if (!saved || diag.stopped())
        return;
    auto &chosen = saved.mapped();
    auto &def = *chosen.source;
    auto &inst = instances.at(workspace->program.types[id].name);
    if (def.forward) {
        diag.report(D::err_generic_definition, site, {def.name.text, display_names.at(inst.name)})
            .note(D::note_declaration, def.name.site, {def.name.text});
        return;
    }
    layouts_started.emplace(&def, site);
    auto &ctx = chosen.context;
    ctx.visibility = def.order;
    ctx.definition = def.position;
    ctx.compiler_body = false;
    ctx.concrete = true;
    ctx.names = LocalScope(def.enclosing);
    for (size_t j = 0; j < def.binders.size(); ++j)
        ctx.names.bind(def.binders[j].name.text, chosen.binders[j]);
    in_definition(def.author, [&] {
        enter(CompilerFrame::Kind::Preparation, display_names.at(inst.name), site, def.name.site,
              ctx.origin, visible_values(ctx));
        Tokens concrete = def.prefix;
        concrete.front().comment =
            "struct " + def.name.text + describe_arguments(def.module, inst.arguments);
        concrete.push_back(def.name.spell(inst.name));
        if (!def.result.empty())
            rewrite(def.result, ctx, concrete);
        append(concrete, def.body);
        for (auto &t : concrete)
            if (!t.origin)
                t.origin = ctx.origin;
        Tokens prepared;
        if (!diag.stopped())
            item(concrete, ctx, prepared);
        for (auto &impl : groups.at(inst.family).implementations) {
            if (diag.stopped())
                break;
            if (impl.target != &def)
                continue;
            auto target = ctx;
            target.names = LocalScope(impl.enclosing);
            for (size_t j = 0; j < impl.binders.size(); ++j)
                target.names.bind(impl.binders[j].name.text, chosen.binders[j]);
            Tokens implementation = {generated(impl.name, "impl", Kind::Keyword),
                                     impl.name.spell(inst.name)};
            append(implementation, impl.body);
            item(implementation, target, prepared);
        }
        if (!diag.stopped())
            workspace->definition(def.module, prepared);
        leave(site);
    });
}

void Session::record(View v, Context &ctx, Tokens &out, size_t head) {
    auto brace = std::find(v.begin(), v.end(), "{");
    if (brace == v.end()) {
        rewrite(v, ctx, out);
        return;
    }
    auto i = size_t(brace - v.begin()), end = matching(v, i);
    if (end >= v.size() || head >= i) {
        expected(brace->site, "a complete type body");
        return;
    }
    Tokens prepared;
    if (v[0] != "impl")
        workspace->reserve(ctx.module, v.first(i), head);
    if (diag.stopped())
        return;
    rewrite(v.first(i + 1), ctx, prepared);
    auto inner = ctx;
    inner.scope = v[0] == "impl" ? Context::Scope::Impl : Context::Scope::Structure;
    inner.owner = v[head].text;
    inner.names.enter();
    inner.concrete = false;
    bool delayed = instances.contains(inner.owner) || inputs.modules[ctx.module].standard;
    inner.after_layout = !delayed && inner.scope == Context::Scope::Structure;
    inner.defer_methods = delayed || inner.after_layout;
    ++inner.depth;
    auto before = frames.back().variables.size();
    prepare(v.subspan(i + 1, end - i - 1), inner, prepared);
    cleanup(inner.module, inner.names.owned());
    frames.back().variables.resize(before);
    prepared.push_back(v[end]);
    append(out, prepared);
}

Token Session::owner_token(ModuleId module, const std::string &owner, const Token &t) const {
    auto token = generated(t, owner, Kind::Name);
    auto &p = workspace->program;
    if (auto it = p.registry.find(inputs.modules[module].name + "::" + owner);
        it != p.registry.end())
        token.site = workspace->location(p.symbols[it->second].span).source;
    return token;
}

void Session::request_method(front::SymbolId symbol) {
    if (auto it = method_of.find(symbol); it != method_of.end()) {
        auto &method = methods.at(it->second - 1);
        if (!method.requested) {
            method.requested = true;
            queue.emplace_back(it->second);
        }
    }
}

void Session::prepare_method(uint32_t index) {
    auto &saved = methods.at(index - 1);
    auto ctx = saved.context;
    auto &site = saved.source[saved.head];
    if (saved.source.back() == ";") {
        diag.report(D::err_generic_definition, site.site,
                    {site.text, ctx.owner + "::" + site.text});
        return;
    }
    Tokens body{generated(site, "impl", Kind::Keyword), owner_token(ctx.module, ctx.owner, site),
                generated(site, "{")};
    if (auto it = display_names.find(ctx.owner); it != display_names.end())
        body.front().comment = "impl " + display_type(ctx.module, it->second);
    procedure(saved.source, ctx, body, saved.head);
    if (diag.stopped())
        return;
    body.push_back(generated(site, "}"));
    emit(body, ctx.module);
    workspace->sync();
    if (!publishing)
        publish_after();
}

// Called after layout and before the checker visits field defaults and
// method bodies. In particular, defaultability is a fact about the resolved
// field type and cannot be determined by scanning for the spelling "mut".
void complete_structure(front::Program &p, syntax::DeclId key, front::TypeId owner) {
    using namespace syntax;
    auto &record = p.tree.decls[key];
    auto &t = p.types[owner];
    auto &attrs = p.symbols[t.declaration].attrs;
    auto site = record.name.span;
    auto add = [&](Decl::Kind kind, const std::vector<DeclId> &fields) {
        Decl fn{kind};
        fn.implicit = true;
        fn.forward = true;
        fn.span = site;
        fn.attributes.push_back({{"fieldwise", site}, {}, false, site});
        fn.name = {kind == Decl::Copy ? "copy" : "init", site};
        fn.receiver = kind == Decl::Copy ? Receiver::Borrow : Receiver::MutBorrow;
        Decl self{Decl::Parameter};
        self.span = site;
        self.name = {"self", site};
        self.mut = kind != Decl::Copy;
        self.receiver = fn.receiver;
        fn.members.push_back(p.tree.decls.add(std::move(self)));
        if (kind == Decl::Copy) {
            Type type{Type::Named};
            type.name.parts.push_back(record.name);
            type.span = site;
            fn.type = p.tree.types.add(std::move(type));
        }
        for (auto field : fields) {
            auto &f = p.tree.decls[field];
            Decl param{Decl::Parameter};
            param.type = f.type;
            param.span = f.span;
            param.name = f.name;
            fn.members.push_back(p.tree.decls.add(std::move(param)));
        }
        record.members.push_back(p.tree.decls.add(std::move(fn)));
    };
    bool can_init = t.constructors.empty();
    bool can_default = !t.base || bool(p.default_init(t.base));
    bool can_copy = t.advanced && !t.copy && !attrs.nocopy && !attrs.norelocate && !t.drop &&
                    (!t.base || p.types[t.base].copyable);
    std::vector<DeclId> fields;
    for (auto field : t.fields) {
        auto &s = p.symbols[field];
        if (s.name == "_")
            continue;
        auto &f = p.tree.decls[s.declaration];
        if (!p.types[s.type].copyable)
            can_copy = false;
        if (s.attrs.noinit && p.types[s.type].advanced)
            can_init = false;
        if (s.attrs.noinit || f.value)
            continue;
        fields.push_back(s.declaration);
        auto id = s.type;
        while (p.types[id].kind == front::Kind::Array)
            id = p.types[id].element;
        auto &e = p.types[id];
        if (!f.mut || (e.kind == front::Kind::Enum && !e.enumerators.contains(0)) ||
            (e.kind == front::Kind::Record && !e.is_union && !e.foreign &&
             (s.under_aligned || !p.default_init(id))))
            can_default = false;
    }
    if (can_init) {
        if (!t.base && !fields.empty())
            add(Decl::Constructor, fields);
        if (can_default)
            add(Decl::Constructor, {});
    }
    if (can_copy)
        add(Decl::Copy, {});
}
} // namespace huc::stage

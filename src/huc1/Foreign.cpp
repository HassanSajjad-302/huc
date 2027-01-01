#include "huc1/Workspace.h"

namespace huc::stage {
// A type supplied by a caller retains its identity. In particular two
// independent C units can use the same typedef for unrelated records.
// Reopen the supplying section for an alias when a second lookup would
// change the type. Only a retained use keeps that alias in the output.
void Workspace::import_type(ModuleId target, front::TypeId id, Span site) {
    if (!id || session.diag.stopped())
        return;
    auto &t = program.types[id];
    if (t.pointer() || t.kind == front::Kind::Array) {
        import_type(target, t.element, site);
        return;
    }
    if (t.callable()) {
        for (auto param : t.signature.parameters)
            import_type(target, param, site);
        import_type(target, t.signature.result, site);
        return;
    }
    if (!t.foreign || t.kind != front::Kind::Record || type_views[target].contains(id))
        return;
    auto &fact = foreign.type(t.foreign);
    auto &to = session.inputs.modules[target];
    auto usable = [&](std::string_view name) {
        auto decl = foreign.lookup(positions.at(std::string(name)), fact.spelling, site, false);
        if (!decl || foreign.decl(decl).kind != foreign::Entity::Type)
            return false;
        auto &other = foreign.type(foreign.decl(decl).type);
        return other.kind == foreign::Kind::Record && other.identity == fact.identity;
    };
    auto local = positions.at(to.name);
    if (usable(to.name) &&
        (local.unit == fact.completed.unit || foreign.complete(t.foreign, local)))
        return;
    auto receive = [&](const std::string &qualified) {
        type_views[target][id] = qualified;
        auto local_name =
            "__huc_view_" + foreign::Session::digest(to.name + ":" + qualified).substr(0, 16);
        Token word{qualified, site};
        Tokens binding{generated(word, "type", Kind::Keyword),
                       generated(word, local_name, Kind::Name), generated(word, "="), word,
                       generated(word, ";")};
        generated_aliases.insert(local_name);
        session.display_names[local_name] = t.name;
        session.emit(binding, target);
        sync();
        if (!session.diag.stopped())
            layout_aliases[{to.name, id}].symbol = program.registry.at(to.name + "::" + local_name);
    };
    auto found = foreign_aliases.find(id);
    if (found != foreign_aliases.end()) {
        receive(found->second);
        return;
    }
    ModuleId owner;
    for (auto module : session.inputs.order) {
        auto &name = session.inputs.modules[module].name;
        if (positions.at(name).unit == fact.completed.unit && usable(name)) {
            owner = module;
            break;
        }
    }
    if (!owner) {
        session.diag.report(D::err_foreign_spelling, site, {t.name});
        return;
    }
    auto &source = session.inputs.modules[owner];
    auto name =
        "__huc_c_" + foreign::Session::digest(source.name + "::" + fact.spelling).substr(0, 16);
    auto qualified = qualifier(source.name) + "::" + name;
    Token word{t.name, site};
    Tokens alias{generated(word, "type", Kind::Keyword), generated(word, name, Kind::Name),
                 generated(word, "="), word, generated(word, ";")};
    generated_aliases.insert(name);
    session.display_names[name] = t.name;
    foreign_aliases[id] = qualified;
    session.emit(alias, owner);
    sync();
    if (!session.diag.stopped()) {
        alias_symbols[id] = program.registry.at(source.name + "::" + name);
        receive(qualified);
    }
}

std::string Workspace::spell(ModuleId module, front::TypeId id, Span site) {
    if (!id || session.diag.stopped())
        return {};
    import_type(module, id, site);
    return spelling(id, module);
}

void Workspace::carry(Binding &binding, ModuleId target, Span site) {
    if (binding.form == Binding::Form::List) {
        for (auto &entry : binding.entries)
            carry(entry, target, site);
    } else if (binding.form == Binding::Form::Type && binding.identity) {
        import_type(target, binding.identity, binding.site ? binding.site : site);
        if (!session.diag.stopped())
            binding.type = spelling(binding.identity, target);
    }
}
foreign::Position Workspace::position(ModuleId module) const {
    auto &m = session.inputs.modules[module];
    auto pos = positions.at(m.name);
    // The provider indexes its headers before it prints any of its C.
    if (m.standard)
        pos.block = session.library.at("").size();
    return pos;
}
Workspace::CContext *Workspace::context(OriginId origin) {
    for (auto id = origin; id;) {
        if (auto it = views.find(id); it != views.end())
            return &it->second;
        auto &item = session.sources.origins[id];
        id = item.written ? *item.written : item.parent;
    }
    return nullptr;
}

// A request records the facts it supplies, independent of the instance
// key. Forwarding an argument adds a dependency on the earlier request.
// Propagate only facts actually used, including after a body is reused.
bool Workspace::need(Requirement &first, front::TypeId type, Span operation) {
    std::vector<Requirement *> work{&first};
    std::set<Requirement *> seen;
    while (!work.empty()) {
        auto request = work.back();
        work.pop_back();
        if (!seen.insert(request).second)
            continue;
        if (!request->operation)
            request->operation = operation;
        if (request->missing) {
            auto &d = session.diag.report(D::err_c_incomplete, request->missing,
                                          {program.types[type].name});
            d.note(D::note_source, operation);
            d.notes.back().detail = "this operation requires the complete type";
            return false;
        }
        for (auto parent : request->parents)
            work.push_back(parent);
    }
    return true;
}

void Workspace::request_view(const Context &ctx, std::string instance,
                             const std::vector<Binding> &args, Span site) {
    if (!ctx.origin || !ctx.definition.unit)
        return;
    auto &view = views[ctx.origin];
    view.definition = ctx.definition;
    auto parent = context(ctx.enclosing_request);
    if (!ctx.request.unit)
        return;
    std::set<front::TypeId> seen;
    auto record = [&](auto &self, front::TypeId id) -> void {
        if (!id || !seen.insert(id).second || session.diag.stopped())
            return;
        auto &type = program.types[id];
        if (type.pointer() || type.kind == front::Kind::Array)
            self(self, type.element);
        if (type.callable()) {
            self(self, type.signature.result);
            for (auto arg : type.signature.parameters)
                self(self, arg);
        }
        if (type.kind != front::Kind::Record)
            return;
        if (type.foreign) {
            auto &fact = requirements[{instance, id}];
            view.types[id] = &fact;
            if (parent && parent->types.contains(id))
                fact.parents.insert(parent->types.at(id));
            else if (!foreign.complete(type.foreign, ctx.request) && !fact.missing)
                fact.missing = site;
            if (fact.operation)
                need(fact, id, fact.operation);
        }
        for (auto field : type.fields)
            self(self, program.symbols[field].type);
        self(self, type.base);
    };
    for (auto &arg : args)
        if (arg.form == Binding::Form::Type)
            record(record, arg.identity);
}

std::optional<bool> Workspace::complete(front::TypeId id, Span where) {
    auto at = location(where);
    auto view = context(at.origin);
    if (!view)
        return {};
    bool written = false;
    if (auto piece = pieces.find(where.file); piece != pieces.end()) {
        auto &names = piece->second.text.written_c;
        auto pos = names.lower_bound(where.begin);
        written = pos != names.end() && *pos < where.end;
    }
    if (auto it = view->types.find(id); !written && it != view->types.end()) {
        queried_layouts.insert(id);
        return need(*it->second, id, at.source);
    }
    return foreign.complete(program.types[id].foreign, view->definition);
}

void Workspace::check_c_name(const Context &ctx, const Token &name) {
    auto source = foreign.lookup(ctx.definition, name.text, name.site);
    if (!source || diagnostics.stopped()) {
        check_errors();
        return;
    }
    if (ctx.definition.unit != position(ctx.module).unit)
        check_c_target(source, ctx.module, name.site);
}

bool Workspace::foreign_type(const Context &ctx, const Token &name) {
    auto view = ctx.definition.unit ? ctx.definition : position(ctx.module);
    auto symbol = foreign.lookup(view, name.text, name.site, false);
    return symbol && foreign.decl(symbol).kind == foreign::Entity::Type;
}
std::string Workspace::foreign_identity(foreign::DeclId symbol) const {
    auto &decl = foreign.decl(symbol);
    if (!decl.link_name.empty())
        return "external " + decl.link_name;
    return "private " + foreign.dependencies(decl.unit).module + "::" + decl.name;
}
void Workspace::check_c_target(foreign::DeclId source, ModuleId module, Span site) {
    auto target = position(module);
    auto &a = foreign.decl(source);
    if (a.unit == target.unit)
        return;
    auto other = foreign.lookup(target, a.name, site, false);
    bool same = false;
    if (other) {
        auto &b = foreign.decl(other);
        if (a.kind == b.kind) {
            auto &left = foreign.type(a.type), &right = foreign.type(b.type);
            if (a.kind == foreign::Entity::Type)
                same = (left.kind == foreign::Kind::Record) ? left.identity == right.identity
                                                            : left.spelling == right.spelling;
            else if (a.kind == foreign::Entity::Constant)
                same = a.constant == b.constant;
            else
                same = !a.link_name.empty() && a.link_name == b.link_name &&
                       left.spelling == right.spelling;
        }
    }
    if (!same)
        session.diag.report(D::err_foreign_context, site,
                            {"c::" + a.name, session.inputs.modules[module].name});
}
} // namespace huc::stage

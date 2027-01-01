#include "huc1/Workspace.h"
#include <algorithm>

namespace huc::stage {
namespace {
// Binder names are local to a header. Match positions, including names
// used by the types of later binders and by the specialization pattern.
std::string normalized(View v, const Definition &d) {
    std::string text;
    for (auto &t : v) {
        if (t == "=")
            break;
        auto it = std::find_if(d.binders.begin(), d.binders.end(),
                               [&](auto &b) { return b.name.text == t.text; });
        std::string name =
            it == d.binders.end() ? t.text : "$" + std::to_string(it - d.binders.begin());
        for (size_t i = 0; i < d.parameters.size(); ++i) {
            auto &param = d.parameters[i].name;
            if (t == param.text) {
                name = "%" + std::to_string(i);
                break;
            }
            if (t.text.starts_with(param.text + "_")) {
                auto tail = t.text.substr(param.text.size() + 1);
                if (!tail.empty() && tail.find_first_not_of("0123456789") == std::string::npos) {
                    name = "%" + std::to_string(i) + " [ " + tail + " ]";
                    break;
                }
            }
        }
        text += name + " ";
    }
    return text;
}
bool same_target(const Definition &d, const Definition &block) {
    if (d.kind != "struct" || d.author != block.author || d.forward || d.pattern != block.pattern ||
        d.binders.size() != block.binders.size())
        return false;
    for (size_t i = 0; i < d.binders.size(); ++i)
        if (normalized(d.binders[i].type, d) != normalized(block.binders[i].type, block))
            return false;
    return normalized(d.angles, d) == normalized(block.angles, block);
}
} // namespace

void Session::complete_forward(Definition &prior, Definition next) {
    auto mismatch = [&](std::string why) {
        diag.report(D::err_family_forward, next.name.site, {next.name.text, std::move(why)})
            .note(D::note_declaration, prior.name.site, {prior.name.text});
    };
    if (prior.kind != next.kind || prior.published != next.published)
        return mismatch("different kind or visibility");
    if (prior.binders.size() != next.binders.size() ||
        prior.parameters.size() != next.parameters.size())
        return mismatch("different parameter counts");
    for (size_t i = 0; i < prior.binders.size(); ++i) {
        auto &old = prior.binders[i].type;
        auto &now = next.binders[i].type;
        if (std::find(now.begin(), now.end(), "=") != now.end())
            return mismatch("a default belongs on the first declaration");
        if (normalized(old, prior) != normalized(now, next))
            return mismatch("different binder types");
        // Keep the first declaration's defaults, rebinding names of
        // earlier binders by their position in the two headers.
        for (auto it = std::find(old.begin(), old.end(), "="); it != old.end(); ++it) {
            auto token = *it;
            for (size_t j = 0; j < i; ++j)
                if (prior.binders[j].name == it->text) {
                    token.text = next.binders[j].name.text;
                    break;
                }
            now.push_back(std::move(token));
        }
    }
    for (size_t i = 0; i < prior.parameters.size(); ++i) {
        auto &a = prior.parameters[i], &b = next.parameters[i];
        if (normalized(a.type, prior) != normalized(b.type, next) ||
            (a.name == "self") != (b.name == "self") ||
            (a.name == "self" && compact(a.prefix) != compact(b.prefix)))
            return mismatch("different parameter types or permissions");
    }
    if (prior.kind != "struct" && normalized(prior.result, prior) != normalized(next.result, next))
        return mismatch("different result types or permissions");
    auto convention = [](View prefix) {
        auto i = std::find(prefix.begin(), prefix.end(), "callconv");
        return i != prefix.end() && prefix.end() - i >= 4 ? compact(View(i, i + 4)) : std::string{};
    };
    if (convention(prior.prefix) != convention(next.prefix))
        return mismatch("different calling conventions");
    if (!next.forward) {
        for (auto &work : queue)
            if (auto task = std::get_if<Pending>(&work); task && task->source == &prior)
                rebind(*task, prior, next);
        for (auto &[id, task] : deferred)
            if (task.source == &prior)
                rebind(task, prior, next);
        next.id = prior.id;
        state.symbols[prior.id].definition = next.name.site;
        prior = std::move(next);
    }
}

// The request fixed types and permissions. A matching definition owns
// the local names and parameter attributes used by the body.
void Session::rebind(Pending &task, const Definition &prior, const Definition &next) {
    auto &ctx = task.context;
    auto name = task.header.at(prior.prefix.size()).text;
    auto &inst = instances.at(name);
    auto previous = std::exchange(ctx.locals, next.enclosing);
    ctx.definition = next.position;
    ctx.visibility = next.order;
    ctx.runtime.clear();
    ctx.local_sites.clear();
    ctx.mutable_names.clear();
    ctx.permissions.clear();
    for (size_t i = 0; i < prior.binders.size(); ++i) {
        auto &n = next.binders[i].name;
        auto binding = std::make_shared<Binding>(*previous.at(prior.binders[i].name.text));
        binding->name = n.text;
        binding->site = n.site;
        binding->id = declare(StageSymbol::Kind::Binder, n, binding->type);
        ctx.locals[n.text] = std::move(binding);
    }
    for (size_t i = 0; i < prior.parameters.size(); ++i) {
        auto it = previous.find(prior.parameters[i].name.text);
        if (it == previous.end() || it->second->form != Binding::Form::List || it->second->binder)
            continue;
        auto &n = next.parameters[i].name;
        auto list = std::make_shared<Binding>(*it->second);
        list->name = n.text;
        list->site = n.site;
        for (size_t j = 0; j < list->entries.size(); ++j) {
            auto &entry = list->entries[j];
            entry.name = n.text + "_" + std::to_string(j);
            entry.site = n.site;
            entry.tokens = {n.spell(entry.name)};
        }
        ctx.locals[n.text] = std::move(list);
    }
    task.header = function_header(next, inst, ctx, {});
}

Tokens Session::function_header(const Definition &def, const Instance &inst, Context &ctx,
                                View receiver) {
    auto &m = inputs.modules[def.module];
    auto first = at(def.prefix, 0, "pub") ? 2u : 1u;
    Tokens out = def.prefix;
    if (at(def.prefix, first, "["))
        out = attributes(def.prefix, first, ctx);
    if (diag.stopped())
        return {};
    auto put = [&](std::string text, Kind kind = Kind::Punctuation) {
        out.push_back(generated(def.name, std::move(text), kind));
    };
    auto source_type = [](View pattern, const std::string &resolved) {
        if (at(pattern, 0, "usize") || at(pattern, 0, "isize")) {
            auto source = compact(pattern);
            if (canonical(source) == resolved)
                return source;
        }
        return resolved;
    };
    put(inst.name, Kind::Name);
    put("(");
    append(out, receiver);
    auto desc = "fn " + def.name.text +
                (def.generic ? describe_arguments(m.id, inst.arguments) : "") + "(" +
                compact(receiver);
    size_t i = 0;
    for (auto &param : def.parameters) {
        if (param.name == "self")
            continue;
        auto add = [&](const std::string &name) {
            if (i || !receiver.empty()) {
                put(",");
                desc += ", ";
            }
            append(out, param.prefix);
            out.push_back(param.name.spell(name));
            put(":");
            auto type = source_type(param.type, inst.parameters.at(i++));
            put(type);
            if (!param.prefix.empty() && param.prefix.back() == "mut")
                desc += "mut ";
            desc += name + ": " + display_type(m.id, type);
        };
        auto list = ctx.locals.find(param.name.text);
        if (list != ctx.locals.end() && list->second->form == Binding::Form::List &&
            !list->second->binder) {
            for (auto &entry : list->second->entries)
                add(entry.name);
        } else
            add(param.name.text);
    }
    put(")");
    put("->");
    auto result = source_type(def.result, inst.result);
    put(result);
    for (auto &t : out)
        if (!t.origin)
            t.origin = ctx.origin;
    out.front().comment = desc + ") -> " + display_type(m.id, result);
    return out;
}

void Session::implementation(Definition impl, Group &group) {
    for (auto &def : group.definitions) {
        if (!same_target(def, impl))
            continue;
        if (auto it = layouts_started.find(&def); it != layouts_started.end()) {
            diag.report(D::err_late_impl, impl.name.site, {def.name.text})
                .note(D::note_specialization, it->second, {def.name.text});
            return;
        }
        impl.target = &def;
        group.implementations.push_back(std::move(impl));
        return;
    }
    auto &error = diag.report(D::err_generic_impl, impl.name.site, {impl.name.text});
    if (!group.definitions.empty())
        error.note(D::note_declaration, group.definitions.front().name.site, {impl.name.text});
}

bool Session::valid_header(const Definition &def) {
    bool builder = def.kind == "fn1";
    bool function = def.kind == "fn" || builder;
    if (def.kind == "let" &&
        (!def.result.empty() || def.forward || def.prefix.size() != 1u + def.published)) {
        diag.report(D::err_generic_let_header, def.name.site, {def.name.text});
        return false;
    }
    if (builder && def.prefix.size() != 1u + def.published) {
        diag.report(D::err_builder_header, def.name.site,
                    {def.name.text, "a builder takes no attributes"});
        return false;
    }
    std::set<std::string> names;
    bool defaulted = false;
    for (auto &b : def.binders) {
        auto reject = [&](std::string reason) {
            diag.report(D::err_binder, b.name.site, {b.name.text, std::move(reason)});
            return false;
        };
        if (b.name.kind != Kind::Name || b.name == "_")
            return reject("its name must be an identifier");
        if (!names.insert(b.name.text).second)
            return reject("duplicate binder");
        if (!b.prefix.empty())
            return reject("a binder is fixed and takes no attributes");
        auto eq = std::find(b.type.begin(), b.type.end(), "=");
        auto declared = View(b.type.begin(), eq);
        if (declared.empty())
            return reject("expected a binder type");
        if (std::find(declared.begin(), declared.end(), "auto") != declared.end() &&
            declared.size() != 1)
            return reject("'auto' must stand alone");
        if (declared.size() == 1 && declared[0].kind == Kind::Name && declared[0] != "auto") {
            auto &type = declared.front();
            auto &owner = inputs.modules[def.author];
            if (!names.contains(type.text) && !def.enclosing.contains(type.text) &&
                !owner.declarations.contains(type.text) &&
                !workspace->program.types.named(type.text)) {
                diag.report(D::err_unknown_name, type.site, {type.text});
                return false;
            }
        }
        bool list = compact(declared) == "meta::Args";
        if (eq != b.type.end()) {
            if (def.pattern || def.kind == "impl" || list)
                return reject("a default is not allowed here");
            defaulted = true;
        } else if (defaulted && !list)
            return reject("a required binder cannot follow a default");
    }
    if (!function)
        return true;
    auto permission = [&](View v, const Parameter *parameter, bool receiver = false) {
        for (size_t i = 0; i < v.size(); ++i) {
            if (v[i] != "mut" || !at(v, i + 1, "?"))
                continue;
            auto site = v[i].site.through(v[i + 1].site);
            if (!v[i + 1].adjacent) {
                diag.report(D::err_permission_token, site);
                return false;
            }
            if (!parameter || (receiver ? !(at(v, 0, "&") && i == 1) : i != 0 || v.back() != "*")) {
                diag.report(D::err_permission_position, site,
                            {parameter ? "a nested type" : "a result type"});
                return false;
            }
            if (!def.generic) {
                diag.report(D::err_permission_family, site, {parameter->name.text});
                return false;
            }
        }
        return true;
    };
    for (auto &p : def.parameters) {
        if (builder && (p.name == "self" || !p.prefix.empty())) {
            diag.report(D::err_builder_header, p.name.site,
                        {def.name.text, "captures have no receiver, mut or attributes"});
            return false;
        }
        if (!permission(p.type, &p) || !permission(p.prefix, &p, p.name == "self"))
            return false;
        auto type = compact(p.type);
        if (builder && type == "meta::Block" && &p != &def.parameters.front()) {
            diag.report(D::err_block_parameter, p.name.site, {"the caller block must be first"});
            return false;
        }
        for (size_t i = 0; i < p.type.size(); ++i)
            if (at(p.type, i, "meta") && at(p.type, i + 1, "::") &&
                (at(p.type, i + 2, "Code") || at(p.type, i + 2, "Name") ||
                 at(p.type, i + 2, "Block")) &&
                !(builder && p.type.size() == 3)) {
                diag.report(D::err_builder_storage, p.type[i].site, {type, "this parameter"});
                return false;
            }
    }
    return permission(def.result, nullptr);
}
} // namespace huc::stage

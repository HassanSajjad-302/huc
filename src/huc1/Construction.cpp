#include "huc1/Workspace.h"
#include <algorithm>

namespace huc::stage {
namespace {
struct Substitution {
    Token name;
    std::string type;
    front::TypeId identity;
};
using Form = Binding::Form;
} // namespace

// Resolve every substitution while preparing the body. Construction
// reads just the values named by this fragment, in the executing frame.
// Static captures describe expressions and are never evaluated here.
void Session::constructor(const Token &site, View raw, Context &ctx, Tokens &out) {
    Context saved{ctx.module};
    saved.origin = ctx.origin;
    std::vector<Substitution> inputs;
    std::vector<std::string> parameters;
    Tokens pattern, args;
    std::set<std::string> names;
    for (size_t i = 0; i < raw.size() && !diag.stopped(); ++i) {
        auto word = raw[i];
        pattern.push_back(word);
        if (word != "$") {
            if (auto it = ctx.locals.find(word.text);
                it != ctx.locals.end() && it->second->form == Form::Capture)
                capture_spelling.emplace(word.site, it->second->site);
            continue;
        }
        if (++i == raw.size()) {
            expected(word.site, "a substitution binding");
            return;
        }
        auto n = raw[i];
        if (auto it = ctx.runtime.find(n.text); it != ctx.runtime.end()) {
            pattern.push_back(n);
            if (!names.insert(n.text).second)
                continue;
            auto id = local_type(ctx, n.text, n.site);
            auto type = id ? workspace->spell(ctx.module, id, n.site) : it->second.written;
            if (type.empty() || type == "auto") {
                diag.report(D::err_preparation_value, n.site, {n.text});
                return;
            }
            if (diag.stopped())
                return;
            if (!args.empty())
                args.push_back(generated(n, ","));
            args.push_back(n);
            if (type == "std::String") {
                args.push_back(generated(n, ".view()"));
                type = "std::StringView";
            }
            parameters.push_back(type);
            inputs.push_back({n, type, id});
            continue;
        }
        size_t used = 0;
        auto b = find(ctx, raw.subspan(i, 1), used);
        if (!b) {
            diag.report(D::err_unknown_name, n.site, {n.text});
            return;
        }
        if (b->form == Form::List && at(raw, i + 1, "[")) {
            auto last = matching(raw, i + 1);
            if (last >= raw.size()) {
                expected(n.site, "']'");
                return;
            }
            auto entry = select(*b, raw.subspan(i + 2, last - i - 2), ctx);
            if (diag.stopped())
                return;
            b = std::make_shared<Binding>(std::move(entry));
            n.text = "__huc_entry_" + std::to_string(i);
            i = last;
        }
        if (b->id)
            state.symbols[b->id].uses.push_back(n.site);
        if (b->form == Form::Value && !b->binder && !b->temporary) {
            pattern.push_back(n);
            if (!names.insert(n.text).second)
                continue;
            if (!args.empty())
                args.push_back(generated(n, ","));
            expand_binding(View(&n, 1), ctx, args, b, 1);
            auto type = b->type;
            if (type == "std::String") {
                args.push_back(generated(n, ".view()"));
                type = "std::StringView";
            }
            parameters.push_back(type);
            inputs.push_back({n, type, b->identity});
            continue;
        }
        if (b->form == Form::Value && !b->binder) {
            // Preparation locals (including for1 counters) can leave
            // their scope before the resulting instructions execute.
            auto frozen = std::make_shared<Binding>(*b);
            if (b->storage)
                frozen->value = b->storage->value;
            b = std::move(frozen);
        }
        saved.locals[n.text] = std::move(b);
        pattern.push_back(n);
    }
    if (diag.stopped())
        return;
    auto callee = builtin(
        ctx.module, site, std::move(parameters), "meta::Code",
        [this, saved = std::move(saved), pattern = std::move(pattern), inputs = std::move(inputs),
         site](auto values, Span where, Diagnostics &errors) {
            auto scope = saved;
            for (size_t i = 0; i < values.size(); ++i) {
                auto &input = inputs[i];
                auto &type = input.type;
                auto &word = input.name;
                auto &arg = values[i];
                Binding b;
                if (type == "meta::Code" || type == "meta::Name") {
                    b = read_handle(arg, type == "meta::Name" ? Form::Name : Form::Code, word.site);
                } else if (type == "std::StringView") {
                    b.bytes = view_bytes(arg, where, errors);
                    if (!b.bytes)
                        return interp::Value{};
                } else {
                    b.value = arg;
                    b.identity = input.identity;
                }
                b.type = type;
                b.name = word.text;
                b.site = word.site;
                scope.locals[word.text] = std::make_shared<Binding>(std::move(b));
            }
            auto code = substitute(pattern, scope);
            if (diag.stopped()) {
                errors.report(D::err_insertion_type, where, {"invalid substitution"});
                return interp::Value{};
            }
            code.site = site.site;
            return save_handle(std::move(code));
        });
    out.push_back(generated(site, callee, Kind::Name));
    out.push_back(generated(site, "("));
    append(out, args);
    out.push_back(generated(site, ")"));
}
} // namespace huc::stage

#include "huc/common/Numbers.h"
#include "huc1/Workspace.h"
#include <algorithm>
#include <charconv>

namespace huc::stage {
namespace {
using Form = Binding::Form;
Binding typed(std::string t, Span site = {}, front::TypeId type = {}) {
    Binding b;
    b.form = Form::Type;
    b.type = canonical(std::move(t));
    b.site = site;
    b.identity = type;
    return b;
}
bool same(const Binding &x, const Binding &y) {
    return x.form == y.form &&
           (x.identity && y.identity ? x.identity == y.identity
                                     : canonical(x.type) == canonical(y.type)) &&
           (x.form == Form::Type ||
            (!x.value_key.empty() && !y.value_key.empty()
                 ? x.value_key == y.value_key
                 : (x.read().bytes == y.read().bytes && x.read().pointers == y.read().pointers &&
                    x.read().members == y.read().members)));
}
std::string list_name(const Definition &d) {
    if (!d.binders.empty() && compact(d.binders.back().type) == "meta::Args")
        return d.binders.back().name.text;
    return {};
}
View base_pattern(View v) {
    if (at(v, 0, "mut")) {
        v = v.subspan(1);
        if (at(v, 0, "?"))
            v = v.subspan(1);
        else if (at(v, 0, "<")) {
            auto i = matching(v, 0);
            if (i == v.size())
                return {};
            v = v.subspan(i + 1);
        }
    }
    return v;
}

// A structural match never runs an operand. Defaults and literal types
// enter only after deductions from concrete operands have been collected.
struct Match {
    Session &session;
    const Definition &decl;
    Bindings bindings;
    std::set<std::string> supplied;
    std::string list;
    bool pattern = false;
    // Two operands that want different things from one binder.
    struct Conflict {
        std::string binder;
        Binding first, second;
    };
    std::optional<Conflict> conflict;

    Match(Session &s, const Definition &d, bool pattern = false)
        : session(s), decl(d), list(list_name(d)), pattern(pattern) {}
    bool binder(std::string_view n) const {
        return std::any_of(decl.binders.begin(), decl.binders.end(),
                           [&](auto &p) { return p.name == n; });
    }
    bool bind(std::string key, const Binding &v) {
        if (supplied.contains(key))
            return true;
        auto &old = bindings[key];
        if (!old) {
            old = std::make_shared<Binding>(v);
            return true;
        }
        if (!same(*old, v))
            conflict = {std::move(key), *old, v};
        return !conflict;
    }
    bool length(size_t n) {
        auto &slot = bindings[list];
        if (!slot) {
            slot = std::make_shared<Binding>();
            slot->form = Form::List;
            slot->name = list;
            slot->entries.resize(n);
        }
        return slot->entries.size() == n;
    }
    bool entry(size_t i, const Binding &b, bool contextual = false) {
        auto &saved = bindings.at(list)->entries.at(i);
        if (saved.type.empty())
            saved = b;
        return supplied.contains(list) || contextual || same(saved, b);
    }
    bool trailing(View v) const {
        v = base_pattern(v);
        if (list.empty() || v.empty() || v.front() != list)
            return false;
        return std::all_of(v.begin() + 1, v.end(), [](auto &t) { return t == "*"; });
    }
    std::optional<std::string> element(View pat, std::string t, bool nested = false) const {
        auto inner = base_pattern(pat);
        if (inner.empty())
            return {};
        bool may_drop = !nested && decl.kind != "fn1";
        if (inner.size() > 1 && inner.back() == "*") {
            bool mut = at(pat, 0, "mut"), choose = at(pat, 1, "?");
            if (!choose &&
                ((mut && !t.starts_with("mut ")) || (!mut && !may_drop && t.starts_with("mut "))))
                return {};
        }
        while (inner.size() > 1 && inner.back() == "*") {
            if (!t.ends_with("*"))
                return {};
            t = pointee(t);
            inner = inner.first(inner.size() - 1);
        }
        return t;
    }

    bool group(const std::vector<View> &patterns, const std::vector<Binding> &args) {
        bool rest = !patterns.empty() && trailing(patterns.back());
        size_t leading = patterns.size() - rest;
        if (leading > args.size() || (!rest && leading != args.size()))
            return false;
        for (size_t i = 0; i < leading; ++i)
            if (!one(patterns[i], args[i], true))
                return false;
        if (rest) {
            if (!length(args.size() - leading))
                return false;
            for (size_t i = leading; i < args.size(); ++i) {
                auto b = args[i];
                if (b.form == Form::Type) {
                    auto t = element(patterns.back(), b.type, true);
                    if (!t)
                        return false;
                    if (*t != b.type)
                        b.identity = session.workspace->resolve(decl.module, *t, b.site);
                    b.type = *t;
                }
                if (!entry(i - leading, b))
                    return false;
            }
        }
        return true;
    }

    bool one(View v, const Binding &arg, bool nested = false) {
        while (v.size() > 2 && v[0] == "(" && matching(v, 0) + 1 == v.size())
            v = v.subspan(1, v.size() - 2);
        if (v.empty())
            return false;
        // Non-deduced pieces of an ordinary call are checked against
        // their final type by the shared checker after substitution.
        if (v.size() == 1 && binder(v.front().text) && v.front() != list)
            return bind(v.front().text, arg);
        if (!pattern && std::none_of(v.begin(), v.end(), [&](auto &t) {
                return binder(t.text) && !supplied.contains(t.text);
            }))
            return true;
        // The declaration has already looked up what is concrete.
        if (v.size() == 1 && v[0].substitution)
            return same(session.substitutions[v[0].substitution], arg);
        auto t = canonical(arg.type);
        if (arg.form == Form::Value)
            return compact(v) == value_word(arg);
        if (arg.identity) {
            auto &p = session.workspace->program;
            auto &actual = p.types[arg.identity];
            auto argument = [&](front::TypeId id) {
                return typed(session.workspace->spelling(id, decl.module), arg.site, id);
            };
            if (v[0] == "fn" && at(v, 1, "(")) {
                if (!actual.callable() || actual.signature.calling != front::Convention::Native)
                    return false;
                auto close = matching(v, 1);
                if (!at(v, close + 1, "->"))
                    return false;
                std::vector<Binding> params;
                for (auto id : actual.signature.parameters)
                    params.push_back(argument(id));
                return group(split(v.subspan(2, close - 2), true), params) &&
                       one(v.subspan(close + 2), argument(actual.signature.result), true);
            }
            if (v.back() == "*") {
                if (!actual.pointer())
                    return false;
                bool mut = at(v, 0, "mut"), choose = mut && at(v, 1, "?");
                if (!choose && mut != actual.writable &&
                    (mut || pattern || nested || decl.kind == "fn1"))
                    return false;
                return one(base_pattern(v.first(v.size() - 1)), argument(actual.element), true);
            }
            if (v.back() == "]" && v.size() >= 4 && at(v, v.size() - 3, "[")) {
                if (actual.kind != front::Kind::Array)
                    return false;
                Binding count;
                count.site = arg.site;
                count.type = "u64";
                count.identity = front::usize_type;
                count.data = interp::Value::number(actual.count, 8);
                return one(v.first(v.size() - 3), argument(actual.element), true) &&
                       one(v.subspan(v.size() - 2, 1), count, true);
            }
            if (pattern && v.size() == 1 && !binder(v[0].text)) {
                if (auto known = p.types.named(v[0].text))
                    return known == arg.identity;
                auto it =
                    p.registry.find(session.inputs.modules[decl.module].name + "::" + v[0].text);
                if (it != p.registry.end() && p.symbols[it->second].is_type())
                    return p.symbols[it->second].type == arg.identity;
            }
        }
        if (v[0] == "fn" && at(v, 1, "(")) {
            auto end = matching(v, 1);
            auto arrow = t.rfind(")->");
            if (!t.starts_with("fn(") || arrow == t.npos || !at(v, end + 1, "->"))
                return false;
            std::vector<Binding> params;
            for (auto &part : components(std::string_view(t).substr(3, arrow - 3)))
                params.push_back(typed(part, arg.site));
            return group(split(v.subspan(2, end - 2), true), params) &&
                   one(v.subspan(end + 2), typed(t.substr(arrow + 3), arg.site), true);
        }
        if (v.back() == "*") {
            bool mut = at(v, 0, "mut");
            bool choose = mut && at(v, 1, "?");
            if (!t.ends_with('*') || (!choose && mut && !t.starts_with("mut ")) ||
                (!mut && (pattern || nested || decl.kind == "fn1") && t.starts_with("mut ")))
                return false;
            return one(base_pattern(v.first(v.size() - 1)), typed(pointee(t), arg.site), true);
        }
        if (v.back() == "]") {
            auto start = t.rfind('[');
            if (start == t.npos || !t.ends_with(']') || v.size() < 4)
                return !pattern;
            auto elem = v.first(v.size() - 3);
            if (!at(v, v.size() - 3, "["))
                return !pattern;
            uint64_t count = 0;
            auto res = std::from_chars(t.data() + start + 1, t.data() + t.size() - 1, count);
            if (res.ec != std::errc{})
                return false;
            Binding n;
            n.type = "u64";
            n.site = arg.site;
            n.data = interp::Value::number(count, 8);
            return one(elem, typed(t.substr(0, start), arg.site), true) &&
                   one(v.subspan(v.size() - 2, 1), n, true);
        }
        if (v.back() == ">") {
            Context scope{decl.module};
            scope.author = decl.author;
            auto family = session.reference(scope, v);
            auto open = family.offset + 1;
            if (!at(v, open, "<") || open + 1 >= v.size())
                return false;
            auto pos = t.rfind("::");
            auto name = arg.identity    ? session.workspace->program.types[arg.identity].name
                        : pos == t.npos ? t
                                        : t.substr(pos + 2);
            auto it = session.instances.find(name);
            if (it == session.instances.end())
                return false;
            if (!family.offset && binder(v.front().text)) {
                Binding constructor{Form::Family};
                constructor.type = it->second.family;
                constructor.site = arg.site;
                if (!bind(v.front().text, constructor))
                    return false;
            } else if (it->second.family != family.key)
                return false;
            return group(split(v.subspan(open + 1, v.size() - open - 2), true),
                         it->second.arguments);
        }
        return !pattern || canonical(compact(v)) == t;
    }
};
} // namespace

bool family_pattern(View pattern) {
    for (size_t i = 0; i < pattern.size(); ++i) {
        if (pattern[i] != "<")
            continue;
        auto end = matching(pattern, i);
        if (end < pattern.size() && std::find(pattern.begin() + i + 1, pattern.begin() + end,
                                              "auto") != pattern.begin() + end)
            return true;
        i = end;
    }
    return false;
}

// An auto in a family application is an independent unnamed binder.
// Match the already prepared initializer once, then check the resulting
// concrete declaration normally. A pointer can still lose permission.
Tokens Session::infer_pattern(View pattern, View words, Context &ctx) {
    auto actual = infer(words, ctx);
    if (diag.stopped())
        return {};
    auto site = span(pattern);
    auto type = actual ? workspace->spelling(actual, ctx.module) : "an untyped initializer";
    auto mismatch = [&] {
        diag.report(D::err_auto_match, site, {spelling(pattern), state.present(type)});
        return Tokens{};
    };
    if (!actual)
        return mismatch();
    Definition local;
    local.kind = "fn";
    local.module = ctx.module;
    local.author = ctx.source();
    Tokens input(pattern.begin(), pattern.end());
    for (auto &word : input) {
        if (word != "auto")
            continue;
        word = generated(word, "$auto" + std::to_string(local.binders.size()), Kind::Name);
        local.binders.push_back({word, {generated(word, "auto", Kind::Keyword)}});
    }
    Match match(*this, local);
    if (!match.one(input, typed(type, site, actual)))
        return mismatch();
    auto scope = ctx;
    for (auto &param : local.binders) {
        auto &n = param.name.text;
        auto b = match.bindings.find(n);
        if (b == match.bindings.end())
            return mismatch();
        b->second->binder = true;
        scope.names.bind(n, b->second);
    }
    Tokens concrete;
    rewrite(input, scope, concrete);
    return concrete;
}

bool Session::deduce(const Definition &fn, std::vector<Binding> &args, std::vector<Operand> &actual,
                     bool call, Context &body, Span site) {
    Match match(*this, fn);
    auto &list = match.list;
    size_t leading = fn.binders.size() - !list.empty();
    auto reject = [&](std::string reason) {
        diag.report(D::err_phase_arguments, site, {fn.name.text, std::move(reason)})
            .note(D::note_declaration, fn.name.site, {fn.name.text});
        return false;
    };
    auto missing = [&](std::string n) {
        diag.report(D::err_binder_deduction, site, {n, fn.name.text})
            .note(D::note_declaration, fn.name.site, {fn.name.text});
        return false;
    };
    // Names a binder, and what the operands say about it.
    auto unfit = [&](const Parameter &param, const Operand &operand) {
        auto &clash = match.conflict;
        auto found = std::find_if(param.type.begin(), param.type.end(),
                                  [&](auto &t) { return match.binder(t.text); });
        auto &name = clash                       ? clash->binder
                     : found != param.type.end() ? found->text
                                                 : param.name.text;
        auto &e = diag.report(D::err_binder_deduction, site, {name, fn.name.text});
        auto note = [&](const Binding &b, std::string reason) {
            auto shown = describe_arguments(fn.module, {b});
            e.note(D::note_candidate, b.site, {shown.substr(1, shown.size() - 2), reason});
        };
        if (clash) {
            note(clash->first, "comes from here");
            note(clash->second, "comes from here");
        } else
            note(typed(operand.type, span(operand.words), operand.identity),
                 "does not have the form '" + spelling(param.type) + "'");
        e.note(D::note_declaration, fn.name.site, {fn.name.text});
        return false;
    };
    if (list.empty() && args.size() > leading)
        return reject("too many angle arguments");
    for (size_t i = 0; i < std::min(leading, args.size()); ++i) {
        auto &key = fn.binders[i].name.text;
        match.bind(key, args[i]);
        match.supplied.insert(key);
    }
    if (!list.empty() && (args.size() > leading || !call)) {
        size_t size = args.size() > leading ? args.size() - leading : 0;
        match.length(size);
        for (size_t i = 0; i < size; ++i)
            match.entry(i, args[leading + i]);
        match.supplied.insert(list);
    }
    if (call) {
        std::vector<const Parameter *> params;
        for (auto &param : fn.parameters)
            if (param.name != "self" && compact(param.type) != "meta::Block")
                params.push_back(&param);
        bool expanding = !params.empty() && match.trailing(params.back()->type);
        size_t prefix = params.size() - expanding;
        if (actual.size() < prefix || (!expanding && actual.size() != prefix)) {
            auto why = std::string("it expects ") + (expanding ? "at least " : "") +
                       std::to_string(prefix) +
                       (prefix == 1 ? " operand and got " : " operands and got ") +
                       std::to_string(actual.size());
            if (fn.kind != "fn1")
                return reject(why);
            diag.report(D::err_builder_call, site, {fn.name.text, why})
                .note(D::note_declaration, fn.name.site, {fn.name.text});
            return false;
        }
        if (expanding && !match.length(actual.size() - prefix))
            return reject("the supplied list has " + std::to_string(args.size() - leading) +
                          " entries for " + std::to_string(actual.size() - prefix) + " operands");
        for (bool contextual : {false, true}) {
            for (size_t i = 0; i < actual.size(); ++i) {
                auto &a = actual[i];
                if ((a.literal || a.untyped) != contextual || a.type.empty())
                    continue;
                auto &param = *params[std::min(i, prefix)];
                if (i >= prefix) {
                    if (match.supplied.contains(list))
                        continue;
                    auto el = match.element(param.type, a.type);
                    if (!el)
                        return missing(list);
                    auto id = *el == a.type ? a.identity
                                            : workspace->resolve(fn.module, *el, span(a.words));
                    if (!match.entry(i - prefix, typed(*el, span(a.words), id), contextual))
                        return missing(list);
                } else {
                    if (contextual && param.type.size() == 1 &&
                        match.bindings.contains(param.type[0].text))
                        continue;
                    if (!match.one(param.type, typed(a.type, span(a.words), a.identity)))
                        return unfit(param, a);
                }
            }
        }
    }
    auto eligible = [&](Binding &b, const std::string &name) {
        if (b.form == Form::Code || b.form == Form::Name || b.form == Form::Block ||
            b.type.starts_with("meta::")) {
            diag.report(D::err_builder_storage, b.site ? b.site : site,
                        {b.type, "an angle argument"});
            return false;
        }
        return b.form != Form::Value || value_argument(b, name, site);
    };
    args.clear();
    for (auto &param : fn.binders) {
        auto &name = param.name.text;
        auto &value = match.bindings[name];
        if (name == list) {
            if (!value)
                match.length(0);
            for (auto &entry : value->entries) {
                if (entry.type.empty())
                    return missing(name);
                if (!eligible(entry, name))
                    return false;
                args.push_back(entry);
            }
        } else {
            if (!value) {
                auto eq = std::find(param.type.begin(), param.type.end(), "=");
                if (eq == param.type.end())
                    return missing(name);
                value = std::make_shared<Binding>(argument(View(eq + 1, param.type.end()), body,
                                                           compact(View(param.type.begin(), eq))));
                if (diag.stopped())
                    return false;
            }
            if (!eligible(*value, name))
                return false;
            args.push_back(*value);
        }
        value->name = name;
        value->site = param.name.site;
        value->id = declare(StageSymbol::Kind::Binder, param.name, value->type);
        value->binder = true;
        body.names.bind(name, value);
    }
    return !diag.stopped();
}

void Session::check_late(const Group &group, const Definition &d) {
    for (auto &prior : group.selections) {
        Match match(*this, d, true);
        if (match.group(split(d.angles, true), prior.arguments) && !narrower(*prior.winner, d)) {
            diag.report(D::err_late_specialization, d.name.site, {d.name.text})
                .note(D::note_specialization, prior.request, {d.name.text});
            return;
        }
    }
}

const Definition *Session::specialize(Group &group, const std::vector<Binding> &args, Context &body,
                                      Span site) {
    auto &primary = group.definitions.front();
    std::vector<std::pair<const Definition *, Bindings>> matches;
    for (auto &candidate : group.definitions) {
        if (!candidate.pattern)
            continue;
        Match matcher(*this, candidate, true);
        if (matcher.group(split(candidate.angles, true), args))
            matches.emplace_back(&candidate, std::move(matcher.bindings));
    }
    const Definition *winner = &primary;
    Bindings chosen;
    if (!matches.empty()) {
        auto best = std::find_if(matches.begin(), matches.end(), [&](auto &a) {
            return std::all_of(matches.begin(), matches.end(), [&](auto &b) {
                return a.first == b.first || narrower(*a.first, *b.first);
            });
        });
        if (best == matches.end()) {
            auto &e = diag.report(D::err_ambiguous_specialization, site, {primary.name.text});
            for (auto &[d, _] : matches)
                e.note(D::note_candidate, d->name.site, {compact(d->angles), "matches"});
            return nullptr;
        }
        winner = best->first;
        chosen = std::move(best->second);
    }
    group.selections.push_back({args, winner, site});
    if (winner == &primary)
        return winner;
    body.names = LocalScope(winner->enclosing);
    for (auto &param : winner->binders) {
        auto &b = chosen[param.name.text];
        if (!b) {
            diag.report(D::err_binder_deduction, site, {param.name.text, winner->name.text});
            return nullptr;
        }
        b->binder = true;
        b->name = param.name.text;
        b->site = param.name.site;
        b->id = declare(StageSymbol::Kind::Binder, param.name, b->type);
        body.names.bind(b->name, b);
    }
    return winner;
}

const Definition *Session::overload(const Group &g, const std::vector<Operand> &actual,
                                    const Context &ctx, bool call, Span site, bool member) {
    struct Candidate {
        const Definition *def;
        front::TypeId signature;
        std::vector<int> ranks;
    };
    // The argument that does not fit, counted from 1. Zero means a wrong number of them.
    struct Rejected {
        const Definition *def;
        front::TypeId signature;
        size_t argument;
    };
    std::vector<Candidate> viable;
    std::vector<Rejected> rejected;
    std::vector<const Definition *> later;
    auto &p = workspace->program;
    workspace->sync();
    if (diag.stopped())
        return nullptr;
    // A literal can have a different type for every viable candidate.
    // Ask the same checker that ranks arguments of overloaded initializers.
    std::vector<syntax::ExprId> expressions(actual.size());
    for (size_t i = 0; i < actual.size(); ++i) {
        auto &a = actual[i];
        if (a.untyped) {
            expressions[i] = a.untyped;
            continue;
        }
        auto &words = a.words;
        bool closed = !words.empty() && std::all_of(words.begin(), words.end(), [](auto &word) {
            return word.kind == Kind::Integer || word.kind == Kind::Float ||
                   word.kind == Kind::Character || word.kind == Kind::String ||
                   word.kind == Kind::Punctuation || word == "true" || word == "false" ||
                   word == "null";
        });
        if (closed)
            expressions[i] = workspace->literal_expression(ctx.module, words);
        if (diag.stopped())
            return nullptr;
    }
    auto wanted = !call && !ctx.destination.empty()
                      ? workspace->resolve(ctx.module, ctx.destination, site)
                      : front::TypeId{};
    for (auto &f : g.definitions) {
        if (f.order > ctx.visibility && f.owner.empty() && !inputs.modules[f.module].standard &&
            (!ctx.additions || !ctx.additions->contains(f.order))) {
            later.push_back(&f);
            continue;
        }
        if (f.forward && std::any_of(g.definitions.begin(), g.definitions.end(), [&](auto &o) {
                return !o.forward && o.concrete == f.concrete;
            }))
            continue;
        auto prefix = inputs.modules[f.module].name + "::";
        front::SymbolId target;
        if (f.owner.empty()) {
            if (auto it = p.registry.find(prefix + f.concrete); it != p.registry.end())
                target = it->second;
        } else if (auto it = p.registry.find(prefix + f.owner); it != p.registry.end())
            target = p.member(p.symbols[it->second].type, f.concrete);
        front::TypeId signature;
        bool receiver = !f.parameters.empty() && f.parameters.front().name == "self";
        if (target)
            signature = p.symbols[target].type;
        else {
            // A recursive body can see its own header before publication.
            Context scope{f.module};
            scope.names = LocalScope(f.enclosing);
            scope.author = f.author;
            front::Signature sig;
            for (auto &param : f.parameters) {
                auto name = param.name == "self" ? f.owner : type(param.type, scope);
                if (param.name == "self" && at(param.prefix, 0, "&"))
                    name = (at(param.prefix, 1, "mut") ? "mut " : "") + name + "*";
                sig.parameters.push_back(workspace->resolve(f.module, name, param.name.site));
            }
            sig.result = workspace->resolve(f.module, type(f.result, scope), f.name.site);
            if (diag.stopped())
                return nullptr;
            signature = p.types.function(sig);
        }
        if (!call) {
            if (wanted && wanted == signature)
                viable.push_back({&f, signature, {}});
            continue;
        }
        auto &params = p.types[signature].signature.parameters;
        size_t skip = member && receiver;
        if (params.size() != actual.size() + skip) {
            rejected.push_back({&f, signature, 0});
            continue;
        }
        Candidate cand{&f, signature, {}};
        for (size_t i = 0; i < actual.size(); ++i) {
            auto expected = params[i + skip];
            auto &a = actual[i];
            int score = -1;
            if (expressions[i])
                score = workspace->rank(ctx.module, expressions[i], expected);
            else if (a.identity)
                score = p.types.rank(a.identity, expected);
            else if (!a.type.empty()) {
                auto actual_type = workspace->resolve(ctx.module, a.type, span(a.words));
                if (actual_type)
                    score = p.types.rank(actual_type, expected);
            } else if (p.types[expected].callable() && !a.words.empty()) {
                auto nested = reference(ctx, a.words);
                if (auto group = groups.find(nested.key); group != groups.end()) {
                    for (auto &def : group->second.definitions) {
                        auto key = inputs.modules[def.module].name + "::" + def.concrete;
                        if (auto symbol = p.registry.find(key);
                            symbol != p.registry.end() &&
                            p.symbols[symbol->second].type == expected)
                            score = 0;
                    }
                }
            }
            if (diag.stopped())
                return nullptr;
            if (score < 0) {
                rejected.push_back({&f, signature, i + 1});
                break;
            }
            cand.ranks.push_back(score);
        }
        if (cand.ranks.size() == actual.size())
            viable.push_back(std::move(cand));
    }
    auto beats = [](const Candidate &a, const Candidate &b) {
        if (a.ranks == b.ranks)
            return false;
        for (size_t i = 0; i < a.ranks.size(); ++i)
            if (a.ranks[i] > b.ranks[i])
                return false;
        return true;
    };
    for (auto &a : viable)
        if (std::all_of(viable.begin(), viable.end(),
                        [&](auto &b) { return a.def == b.def || beats(a, b); }))
            return a.def;
    auto &name = g.definitions.front().name.text;
    if (!call) {
        auto &e = diag.report(D::err_function_selection, site, {name});
        for (auto &f : g.definitions)
            e.note(D::note_candidate, f.name.site, {f.name.text, "declared here"});
        return nullptr;
    }
    auto shown = [&](front::TypeId id) { return state.present(p.types[id].name); };
    if (!viable.empty()) {
        auto &e = diag.report(D::err_ambiguous_call, site, {name});
        for (auto &v : viable)
            if (std::none_of(viable.begin(), viable.end(), [&](auto &o) { return beats(o, v); }))
                e.note(D::note_candidate, v.def->name.site, {shown(v.signature), "is viable"});
        explain_origin(e, ctx.origin);
        return nullptr;
    }
    std::vector<std::string> written;
    std::string text;
    for (auto &a : actual) {
        written.push_back(state.present(compact(a.words)));
        text += (text.empty() ? "" : ", ") + written.back();
    }
    auto &e = diag.report(D::err_no_match, site, {"overload", name + "(" + text + ")"});
    for (auto &[def, signature, argument] : rejected) {
        auto &params = p.types[signature].signature.parameters;
        bool receiver = member && !def->parameters.empty() && def->parameters[0].name == "self";
        auto at = def->name.site;
        std::string reason;
        if (argument) {
            auto &a = actual[argument - 1];
            auto index = argument - 1 + receiver;
            // A literal has no type of its own yet.
            auto type = expressions[argument - 1] ? ""
                        : a.identity              ? shown(a.identity)
                                                  : state.present(a.type);
            reason = "cannot take '" + written[argument - 1] + "'" +
                     (type.empty() ? "" : " of type '" + type + "'") + " as argument " +
                     std::to_string(argument) + " of type '" + shown(params[index]) + "'";
            at = def->parameters[index].name.site;
        } else {
            auto count = params.size() - receiver;
            reason = "expects " + std::to_string(count) + (count == 1 ? " argument" : " arguments");
        }
        e.note(D::note_candidate, at, {shown(signature), reason});
    }
    for (auto def : later)
        e.note(D::note_candidate, def->name.site, {def->name.text, "is declared later"});
    explain_origin(e, ctx.origin);
    return nullptr;
}
} // namespace huc::stage

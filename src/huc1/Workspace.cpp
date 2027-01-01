#include "huc1/Workspace.h"
#include "front/diagnostics/Warnings.h"
#include "llvm/ADT/ScopeExit.h"
#include <algorithm>

namespace huc::stage {
namespace {
bool concrete(const syntax::Tree &tree, syntax::TypeId id) {
    auto &t = tree.types[id];
    if (t.inferred || t.queried)
        return false;
    for (auto param : t.params)
        if (!concrete(tree, param))
            return false;
    return !t.element || concrete(tree, t.element);
}
} // namespace
Workspace::Workspace(Session &s)
    : session(s), arena(s.sources),
      foreign(arena, diagnostics, foreign::configuration(s.request, diagnostics, false, false)),
      checker(program, arena, diagnostics, foreign, s.request,
              {syntax::Language::Huc1, true, complete_structure, nullptr,
               [this](front::TypeId t, Span where) { return complete(t, where); },
               [this](front::TypeId t, Span where) { prepare_record(t, where); }}) {
}

void Workspace::initialize() {
    if (diagnostics.stopped()) {
        check_errors();
        return;
    }
    auto &inputs = session.inputs;
    auto &main = inputs.modules[inputs.root];
    // The printed file is one namespace-switching HUC0 root. Access across
    // authored files is checked during selection, before canonicalization.
    auto &g = program.graph;
    g.root = g.modules.add({main.name, {main.file}});
    g.root_name = main.name;
    g.names[main.name] = g.root;
    g.order.push_back(g.root);
    for (auto id : inputs.order) {
        auto &module = inputs.modules[id];
        g.modules[g.root].visible.insert(module.name);
        foreign::Unit unit{module.name, arena[module.file].path.parent_path()};
        for (auto &edge : module.imports) {
            auto &dep = inputs.modules[edge.module];
            if (edge.compiler_only || dep.standard)
                continue;
            unit.imports.push_back({positions.at(dep.name).unit, edge.exported, edge.site});
        }
        // The scanner already found every top-level C block. Parse each
        // unit once, then advance its visibility boundary in source order.
        View rest = module.items;
        while (!rest.empty()) {
            auto n = next_item(rest);
            auto item = rest.first(n);
            if (item.size() == 3 && item[0] == "extern" && item[2].kind == Kind::CBlock) {
                auto site = item[2].site;
                ++site.begin;
                --site.end;
                unit.blocks.push_back(site);
            }
            rest = rest.subspan(n);
        }
        auto cid = foreign.parse(std::move(unit));
        positions[module.name] = {cid, 0};
        if (diagnostics.stopped()) {
            check_errors();
            return;
        }
    }
    foreign.check_imports();
    if (foreign.unit_count())
        program.types[front::char_type].is_signed = foreign.char_is_signed();
    check_errors();
}

void Workspace::handles() {
    if (program.registry.contains("meta::Code"))
        return;
    // These private signatures provide distinct, opaque VM slots. No
    // declaration or representation crosses the HUC0 printing boundary.
    auto prior = space;
    program.graph.modules[program.graph.root].visible.insert("meta");
    positions["meta"] = positions.at(program.graph.root_name);
    Text text;
    text.append("module meta; struct Code { let __slot:u64; } struct Name { let __slot:u64; }", {});
    accept(std::move(text), Purpose::Private, false);
    space = prior;
}

PrintedRange Workspace::location(Span s) const {
    if (auto it = pieces.find(s.file); it != pieces.end())
        return it->second.text.map(s);
    return {0, 0, s, {}};
}

void Workspace::report(const Diagnostics &reported) {
    for (auto &diag : reported.all()) {
        auto site = location(diag.span);
        std::vector<std::string> args;
        for (auto &a : diag.arguments)
            args.push_back(diag.id == D::err_user ? a.value : session.state.present(a.value));
        auto code = diag.id;
        if (code == D::err_incomplete_type && site.origin && !args.empty() &&
            (args[0] == "size_of" || args[0] == "align_of" || args[0] == "offset_of"))
            code = D::err_completion_context;
        if (code == D::err_array_count)
            code = D::err_array_length;
        if ((code == D::err_type_mismatch || code == D::err_literal_range) && !diag.notes.empty() &&
            diag.notes.front().id == D::note_required_type) {
            auto piece = pieces.find(diag.span.file);
            if (piece != pieces.end() && piece->second.text.array_count &&
                location(diag.notes.front().span).source == piece->second.text.array_count) {
                code = D::err_array_length;
                args.resize(1);
            }
        }
        const CompilerFrame *builder = nullptr;
        if (code == D::err_fallthrough && !session.frames.empty() &&
            session.frames.back().kind == CompilerFrame::Kind::Builder) {
            builder = &session.frames.back();
            code = D::err_builder_call;
            site.source = builder->definition;
            args = {builder->name, "control can reach the end without returning meta::Code"};
        }
        auto &out = session.diag.report(code, site.source, std::move(args));
        out.detail = session.state.present(diag.detail);
        out.notes = diag.notes;
        for (auto &note : out.notes) {
            note.span = location(note.span).source;
            for (auto &a : note.arguments)
                a.value = session.state.present(std::move(a.value));
            note.detail = session.state.present(std::move(note.detail));
        }
        if (code == D::err_unknown_name && session.capture_spelling.contains(site.source)) {
            std::string name(session.sources.text(site.source));
            out.explain("to insert the captured expression, write '$" + name + "'");
            out.note(D::note_declaration, session.capture_spelling.at(site.source), {name});
        }
        if (builder)
            out.note(D::note_insertion, builder->call, {builder->name});
        auto path = session.sources.trace(site.origin);
        // The notes of a compiler call already name the calls that led to
        // the error. The path of a body that serves many calls goes back to
        // the first one. Go on from the outermost call instead.
        auto outer = std::find_if(diag.notes.rbegin(), diag.notes.rend(),
                                  [](auto &note) { return note.id == D::note_evaluation; });
        if (outer != diag.notes.rend()) {
            path.erase(std::find_if(path.begin(), path.end(),
                                    [&](auto id) { return session.first_requests.contains(id); }),
                       path.end());
            for (auto id : session.sources.trace(location(outer->span).origin))
                if (std::find(path.begin(), path.end(), id) == path.end())
                    path.push_back(id);
        }
        for (auto id : path) {
            auto &o = session.sources.origins[id];
            if (o.site != site.source) {
                out.note(D::note_source, o.site);
                out.notes.back().detail = o.description;
            }
        }
        if (session.diag.stopped())
            return;
    }
}
void Workspace::check_errors() {
    if (diagnostics.stopped() && !session.diag.stopped())
        report(diagnostics);
}

Workspace::Purpose Workspace::module_purpose() const {
    return session.inputs.modules[session.current].runtime ? Purpose::Program
                                                           : Purpose::CompilerImport;
}

// A piece owns the map. The source arena owns the only copy of the
// input text. Only printed pieces need the lexical token boundaries again.
Workspace::Piece &Workspace::parse_piece(Text text, Purpose purpose) {
    auto file = arena.add_buffer("preparation-" + std::to_string(pieces.size()) + ".huc1",
                                 std::move(text.bytes));
    text.file = file;
    auto &piece = pieces.emplace(file, Piece{std::move(text), {}, purpose}).first->second;
    piece.type_begin = program.tree.types.size();
    auto &f = piece.syntax;
    f = syntax::parse(program.tree, file, arena, diagnostics, syntax::Language::Huc1,
                      session.request.cancellation);
    if (purpose != Purpose::Program) {
        f.tokens = std::vector<syntax::Token>{};
        f.comments = std::vector<Span>{};
    }
    check_errors();
    return piece;
}

syntax::DeclId Workspace::accept(Text text, Purpose purpose, bool prefix, bool external,
                                 front::SymbolId activation) {
    if (session.diag.stopped())
        return {};
    auto &piece = parse_piece(std::move(text), purpose);
    if (session.diag.stopped())
        return {};
    auto &f = piece.syntax;
    if (prefix && !f.items.empty())
        f.items.erase(f.items.begin());
    return check_piece(piece, external, activation);
}

// Called by the checker at the first operation that requires a selected
// definition. A nested check may switch modules and use its own C aliases.
void Workspace::prepare_record(front::TypeId id, Span site) {
    if (!session.selected_records.contains(id))
        return;
    auto prior = std::exchange(space, session.inputs.modules[session.current].name);
    auto outer = std::exchange(queried_layouts, {});
    bool nested = std::exchange(synchronizing, true);
    auto restore = llvm::scope_exit([&] {
        space = std::move(prior);
        queried_layouts = std::move(outer);
        synchronizing = nested;
    });
    session.prepare_record(id, location(site).source);
}

// A concrete structure and its impl headers occupy one piece. They can
// therefore wait without delaying another declaration from the same file.
void Workspace::definition(ModuleId module, View words) {
    sync();
    if (session.diag.stopped())
        return;
    auto prior = space;
    Text unit;
    unit.append(session.inputs.modules[module].header, session.sources);
    unit.append(words, session.sources);
    if (module != session.current)
        unit.append(session.inputs.modules[session.current].header, session.sources);
    accept(std::move(unit), module_purpose(), false);
    space = prior;
}

void Workspace::resume_ready() {
    if (resuming || waiting.empty())
        return;
    resuming = true;
    auto prior = space;
    while (!waiting.empty() && !session.diag.stopped()) {
        auto found = std::find_if(waiting.begin(), waiting.end(), [&](const auto &entry) {
            auto deps = checker.waiting_for(entry.second.declaration);
            return std::all_of(deps.begin(), deps.end(),
                               [&](auto type) { return program.types[type].complete; });
        });
        if (found == waiting.end())
            break;
        auto ready = waiting.extract(found);
        check_piece(pieces.at(ready.key()), false, {}, &ready.mapped());
    }
    space = prior;
    resuming = false;
}

syntax::DeclId Workspace::check_piece(Piece &piece, bool external, front::SymbolId activation,
                                      const Suspended *resume) {
    auto file = piece.text.file;
    auto &f = piece.syntax;
    auto publish = piece.purpose == Purpose::Program;
    syntax::DeclId last;
    auto expr = f.expr_begin;
    for (auto id : f.items) {
        queried_layouts.clear();
        auto previous_symbols = program.symbols.size();
        auto previous_refs = program.references.size();
        if (resume && resume->declaration == id) {
            previous_symbols = resume->first_symbol;
            previous_refs = resume->first_reference;
            queried_layouts = resume->layouts;
        }
        auto &decl = program.tree.decls[id];
        if (decl.kind == syntax::Decl::Module) {
            space = decl.path.str(".");
        } else if (decl.kind == syntax::Decl::Foreign) {
            ++positions.at(space).block;
        } else {
            if (!piece.text.recipes.empty())
                for (auto m : decl.members) {
                    auto &member = program.tree.decls[m];
                    if (member.forward && piece.text.recipes.contains(member.name.span.begin)) {
                        member.deferred = true;
                        auto recipe = piece.text.recipes.at(member.name.span.begin);
                        member.defined_in_record = session.methods.at(recipe - 1).inline_body;
                    }
                }
            auto target = id;
            if (activation && decl.kind == syntax::Decl::Impl) {
                if (decl.members.size() != 1)
                    throw CompilerError("staging", "expected one activation body", decl.span);
                target = decl.members.front();
            }
            bool can_wait = decl.kind == syntax::Decl::Structure && !decl.forward &&
                            session.instances.contains(decl.name.text);
            checker.check(target, program.graph.root, space, positions.at(space), external,
                          activation, can_wait);
            if (diagnostics.stopped() || session.diag.stopped()) {
                check_errors();
                return {};
            }
            if (can_wait && !checker.waiting_for(id).empty()) {
                waiting.emplace(file, Suspended{id, previous_symbols, previous_refs,
                                                std::move(queried_layouts)});
                return id;
            }
        }
        if (!publish && !external) {
            // Only real source names become editor targets. Probe locals,
            // wrapper results and other private names have no spelling.
            for (auto i = previous_refs; i < program.references.size(); ++i) {
                auto &ref = program.references[i];
                auto &s = program.symbols[ref.symbol];
                if (ref.span.file != file || !s.tracked())
                    continue;
                auto place = location(ref.span);
                if (!place.source || session.sources.text(place.source) != s.name)
                    continue;
                if (ref.declaration) {
                    auto kind = s.kind == front::SymbolKind::Parameter
                                    ? StageSymbol::Kind::Parameter
                                    : StageSymbol::Kind::CompilerVariable;
                    Token word{s.name, place.source, place.origin, Kind::Name};
                    session.execution_symbols[ref.symbol] =
                        session.declare(kind, word, spelling(s.type));
                } else if (auto found = session.execution_symbols.find(ref.symbol);
                           found != session.execution_symbols.end())
                    session.state.symbols[found->second].uses.push_back(place.source);
            }
        }
        auto bind_method = [&](syntax::DeclId member) {
            auto &node = program.tree.decls[member];
            if (node.kind != syntax::Decl::Function && node.kind != syntax::Decl::Constructor &&
                node.kind != syntax::Decl::Copy && node.kind != syntax::Decl::Drop)
                return;
            auto sym = program.binding(member);
            if (!activation && sym && piece.text.recipes.contains(node.name.span.begin)) {
                auto recipe = piece.text.recipes.at(node.name.span.begin);
                session.method_of.emplace(sym, recipe);
                if (session.methods.at(recipe - 1).after_layout)
                    session.after_layout.push_back(recipe);
            }
        };
        bind_method(id);
        if (decl.kind == syntax::Decl::Structure || decl.kind == syntax::Decl::Impl)
            for (auto m : decl.members)
                bind_method(m);
        if (publish && decl.kind != syntax::Decl::Module) {
            auto start = expr;
            while (expr < f.expr_end &&
                   program.tree.exprs[syntax::ExprId{expr}].span.begin < decl.span.end)
                ++expr;
            piece.namespaces[decl.span.begin] = {session.inputs.names.at(space), id};
            track(id, previous_symbols, previous_refs, start, expr);
            if (decl.kind == syntax::Decl::Variable) {
                // The final analysis computes these positions in HUC0.
                // Never expose the private preparation buffer's locations.
                for (auto n = start; n < expr; ++n) {
                    auto &e = program.tree.exprs[syntax::ExprId{n}];
                    if (e.kind == syntax::Expr::Symbol &&
                        (e.op.text == "staged_file" || e.op.text == "staged_line"))
                        program.symbols[program.binding(id)].constant = false;
                }
            }
            for (auto n = previous_symbols; n < program.symbols.size(); ++n) {
                auto &s = program.symbols[front::SymbolId{static_cast<uint32_t>(n)}];
                if (!s.declaration || s.span.file != file)
                    continue;
                auto &binding = program.tree.decls[s.declaration];
                if (binding.type && binding.value && program.tree.types[binding.type].inferred)
                    piece.inferred.push_back(binding.value);
            }
        }
        last = activation && decl.kind == syntax::Decl::Impl ? decl.members.front() : id;
    }
    piece.type_end = program.tree.types.size();
    if (publish) {
        // Type inference can introduce a C alias which must precede
        // this piece. Parsing order and printing order can differ here.
        resolve_spellings(piece);
        output_order.push_back(file);
    }
    resume_ready();
    return last;
}

// A nested request may need the name of the record being prepared.
// Retain the forward only if a printed dependency uses it before layout.
void Workspace::reserve(ModuleId module, View header, size_t head) {
    sync();
    auto &m = session.inputs.modules[module];
    if (session.diag.stopped() || program.registry.contains(m.name + "::" + header[head].text))
        return;
    auto prior = space;
    Text text;
    text.append(m.header, session.sources);
    if (header[0] == "pub")
        text.append(header.first(1), session.sources);
    bool is_union = at(header, header[0] == "pub" ? 1 : 0, "union");
    text.append(is_union ? " union " : " struct ", header[head].site);
    bool attr = false;
    for (const auto &word : header.first(head))
        if (word == "nocopy" || word == "norelocate") {
            text.append(attr ? "," : "[", word.site);
            text.append(word.text, word.site);
            attr = true;
        }
    if (attr)
        text.append("]", header[head].site);
    text.append(header.subspan(head, 1), session.sources);
    text.append(";", header[head].site);
    if (prior != m.name)
        text.append(" module " + prior + ";", {});
    accept(std::move(text), module_purpose(), false);
    if (session.diag.stopped())
        return;
    auto id = program.registry.at(m.name + "::" + header[head].text);
    auto forward = program.symbols[id].declaration;
    omitted.insert(forward);
    reservations.emplace(id, forward);
}

void Workspace::consume(Tokens &pending, Purpose purpose) {
    if (pending.empty() || session.diag.stopped())
        return;
    bool header = pending.front() != "module";
    Text input;
    if (header)
        input.append("module " + space + ";", {});
    input.append(pending, session.sources);
    // A nested declaration can append and consume a new piece during
    // the check. Release the prior tokens before giving it control.
    pending.clear();
    accept(std::move(input), purpose, header);
}

void Workspace::sync() {
    bool nested = std::exchange(synchronizing, true);
    consume(session.program_tokens, module_purpose());
    consume(session.compiler_tokens, Purpose::Private);
    synchronizing = nested;
    if (nested)
        return;
    // Only the record header was needed before layout. Inline ordinary
    // bodies now see all members, before we accept the next source item.
    auto inline_bodies = std::exchange(session.after_layout, {});
    for (auto recipe : inline_bodies) {
        if (session.diag.stopped())
            break;
        session.prepare_method(recipe);
    }
}

front::SymbolId Workspace::port(ModuleId id, std::string_view key, const Binding &b) {
    auto &m = session.inputs.modules[id];
    std::string qualified = m.name + "::" + std::string(key);
    if (auto it = program.registry.find(qualified); it != program.registry.end())
        return it->second;
    auto prior = space;
    space = m.name;
    Text text;
    text.append("module " + space + ";", {});
    text.append(" let mut " + std::string(key) + ": " + b.type + ";", b.site);
    auto decl = accept(std::move(text), Purpose::Private, true, true);
    space = prior;
    return decl ? program.binding(decl) : front::SymbolId{};
}

front::SymbolId Workspace::expression(Text source, Context &ctx, Span where, bool probe) {
    if (session.diag.stopped())
        return {};
    auto &m = session.inputs.modules[ctx.module];
    auto key = m.name + "@" + std::to_string(where.file.index) + ":" + std::to_string(where.begin) +
               ":" + std::to_string(ctx.origin.index) + ":" + source.bytes;
    if (auto f = expressions.find(key); f != expressions.end())
        return f->second;
    auto prior = space;
    space = m.name;
    auto unique = "__huc_private_" + std::to_string(++serial);
    session.display_names[unique] =
        ctx.builder && !ctx.builder_name.empty() ? ctx.builder_name : "compiler expression";
    // The caller supplies a signature and a body. No wrapper identifier
    // is visible in HUC1, even to a later expression with the same text.
    Text unit;
    if (ctx.integer_context == "[]" && !probe)
        unit.array_count = where;
    unit.append("module " + m.name + "; fn " + unique, where, ctx.origin);
    auto start = unit.bytes.size();
    unit.bytes += source.bytes;
    for (auto offset : source.written_c)
        unit.written_c.insert(start + offset);
    for (auto &r : source.ranges)
        unit.ranges.push_back(
            {uint32_t(start + r.begin), uint32_t(start + r.end), r.source, r.origin});
    auto decl = accept(std::move(unit), Purpose::Private, true);
    space = prior;
    if (!decl)
        return {};
    auto fn = program.binding(decl);
    program.registry.erase(m.name + "::" + unique);
    expressions.emplace(std::move(key), fn);
    return fn;
}

// The evaluator only needs the body it is about to enter. Both paths
// use the ordinary verified MIR pipeline. Symbol and type IDs belong to
// this one preparation, including separately prepared activations.
const mir::Body *Workspace::function(front::SymbolId id) {
    if (session.diag.stopped())
        return nullptr;
    if (auto body = mir.function(id))
        return body;
    auto &fn = program.symbols[id];
    if (!fn.definition || fn.attrs.abstract || fn.foreign)
        return nullptr;
    if (!mir::append_function(mir, program, id, arena, diagnostics, session.request.cancellation)) {
        check_errors();
        return nullptr;
    }
    return mir.function(id);
}

const mir::Body *Workspace::destructor(front::TypeId type) {
    if (session.diag.stopped())
        return nullptr;
    if (auto body = mir.destructor(type))
        return body;
    if (!mir::append_destructor(mir, program, type, arena, diagnostics,
                                session.request.cancellation)) {
        check_errors();
        return nullptr;
    }
    return mir.destructor(type);
}

// The final HUC0 check handles all printed definitions. An import1-only
// module has no section there. Its ordinary definitions must still pass
// the lifetime checks even if no compiler expression calls them.
void Workspace::check_compiler_imports() {
    for (auto id : program.functions) {
        auto &fn = program.symbols[id];
        if (!fn.definition || fn.attrs.abstract || fn.foreign)
            continue;
        auto file = program.tree.decls[fn.definition].span.file;
        auto it = pieces.find(file);
        if (it != pieces.end() && it->second.purpose == Purpose::CompilerImport) {
            function(id);
            if (session.diag.stopped())
                return;
        }
    }
}

front::SymbolId Workspace::compiler(ModuleId id, View header, bool forward,
                                    front::SymbolId activation) {
    sync();
    if (session.diag.stopped())
        return {};
    auto prior = space;
    space = session.inputs.modules[id].name;
    Text source;
    source.append("module " + space + ";", {});
    source.append(header, session.sources);
    auto decl = accept(std::move(source), Purpose::Private, true, forward, activation);
    space = prior;
    if (!decl || session.diag.stopped())
        return {};
    auto fn = program.binding(decl);
    if (!forward && !activation)
        program.registry.erase(program.symbols[fn].qualified);
    return fn;
}

front::TypeId Workspace::resolve(ModuleId module, std::string_view type, Span where) {
    if (session.diag.stopped() || type.empty() || type.starts_with("meta::"))
        return {};
    if (auto t = program.types.named(type))
        return t;
    sync();
    auto &name = session.inputs.modules[module].name;
    if (auto it = program.registry.find(name + "::" + std::string(type));
        it != program.registry.end() && program.symbols[it->second].is_type())
        return program.symbols[it->second].type;
    // Use the shared type grammar and the saved module's declaration and
    // C visibility boundary. Never decide nominal equality from a spelling.
    Text text;
    text.append("module " + name + "; type __query = ", where);
    text.append(type, where);
    text.append(";", where);
    auto &piece = parse_piece(std::move(text), Purpose::Private);
    if (session.diag.stopped())
        return {};
    auto &decl = program.tree.decls[piece.syntax.items.back()];
    auto result = checker.resolve(decl.type, program.graph.root, name, positions.at(name));
    check_errors();
    return result;
}

syntax::ExprId Workspace::literal_expression(ModuleId module, View tokens) {
    if (session.diag.stopped() || tokens.empty())
        return {};
    Text text;
    text.append("module " + session.inputs.modules[module].name + "; let __huc_rank:auto=", {});
    text.append(tokens, session.sources);
    text.append(";", {});
    auto &piece = parse_piece(std::move(text), Purpose::Private);
    if (session.diag.stopped())
        return {};
    return program.tree.decls[piece.syntax.items.back()].value;
}

int Workspace::rank(ModuleId module, syntax::ExprId expr, front::TypeId expected) {
    auto &name = session.inputs.modules[module].name;
    auto result = checker.rank(expr, expected, program.graph.root, name, positions.at(name));
    check_errors();
    return result;
}

std::string Workspace::spelling(front::TypeId type, ModuleId context) const {
    auto view = type_views.find(context);
    auto name = type_name(program, type, view == type_views.end() ? nullptr : &view->second);
    std::string out;
    for (size_t i = 0; i < name.size(); ++i) {
        if (name[i] == ' ' && !(i >= 3 && name.substr(i - 3, 3) == "mut") &&
            !(i >= 2 && name.substr(i - 2, 2) == "fn"))
            continue;
        out += name[i];
    }
    return out;
}

void Workspace::resolve_spellings(Piece &piece) {
    for (auto n = piece.type_begin; n < piece.type_end && !session.diag.stopped(); ++n) {
        syntax::TypeId key{n};
        auto &type = program.tree.types[key];
        if (type.span.file != piece.text.file || !program.type_refs[n] ||
            concrete(program.tree, key))
            continue;
        auto position = piece.namespaces.upper_bound(type.span.begin);
        if (position == piece.namespaces.begin())
            continue;
        auto [module, decl] = std::prev(position)->second;
        auto actual = program.type_refs[n];
        auto site = piece.text.map(type.span).source;
        import_type(module, actual, site);
        if (session.diag.stopped())
            return;
        auto view = type_views.find(module);
        auto name = type_name(program, actual, view == type_views.end() ? nullptr : &view->second);
        piece.spellings.emplace(key, std::move(name));
        if (view == type_views.end())
            continue;
        auto mark = [&](auto &self, front::TypeId id) -> void {
            auto &t = program.types[id];
            if (t.pointer() || t.kind == front::Kind::Array)
                self(self, t.element);
            if (t.callable()) {
                self(self, t.signature.result);
                for (auto arg : t.signature.parameters)
                    self(self, arg);
            }
            if (view->second.contains(id)) {
                auto &alias = layout_aliases.at({session.inputs.modules[module].name, id});
                alias.mentions.push_back(decl);
                alias.inferred.push_back(decl);
            }
        };
        mark(mark, actual);
    }
}

void Workspace::select_sections() {
    // Interior module switches are only a device for incremental checking.
    // Keep the root header, then switch only at visible declarations.
    std::string active;
    bool using_std = false;
    syntax::DeclId pending;
    for (auto file : output_order) {
        auto &piece = pieces.at(file);
        for (auto id : piece.syntax.items) {
            auto &d = program.tree.decls[id];
            if (omitted.contains(id))
                continue;
            if (d.kind == syntax::Decl::Impl &&
                std::all_of(d.members.begin(), d.members.end(),
                            [&](auto m) { return omitted.contains(m); })) {
                omitted.insert(id);
                continue;
            }
            if (d.kind == syntax::Decl::Module) {
                if (active.empty())
                    active = d.path.str(".");
                else {
                    omitted.insert(id);
                    pending = id;
                }
                continue;
            }
            if (pending) {
                auto name = program.tree.decls[pending].path.str(".");
                if (name != active) {
                    omitted.erase(pending);
                    active = name;
                }
                pending = {};
            }
            using_std |= active == "std";
        }
    }
    if (!using_std)
        std::erase_if(session.units.units, [](auto &unit) { return unit.module == "std"; });
    else if (!session.library_emitted) {
        auto &m = session.inputs.modules[session.inputs.names.at("std")];
        session.units.units.insert(
            session.units.units.begin(),
            foreign::Dependency{m.name, session.sources[m.file].path.parent_path()});
    }
}

void Workspace::print_program() {
    sync();
    checker.finish();
    check_errors();
    if (!session.diag.stopped())
        check_compiler_imports();
    if (session.diag.stopped())
        return;
    // Prepared pieces form one synthetic module, in preparation order.
    program.graph.modules[program.graph.root].syntax.expr_end = program.exprs.size();
    Diagnostics warnings(session.request.warnings);
    front::warning::discarded_values(program, mir, arena, warnings);
    report(warnings);
    for (auto &[sym, index] : session.method_of)
        if (!session.methods.at(index - 1).requested)
            omitted.insert(program.symbols[sym].declaration);
    if (!retain_c)
        omitted.insert(library_c.begin(), library_c.end());
    select_layouts();
    select_sections();
    for (auto id : output_order) {
        auto &piece = pieces.at(id);
        Emitter em{session.request, session.diag, session.state.output, piece.text,
                   [&](Span site) { session.stop(StageStop::Kind::Print, site); }};
        em.split_methods = true;
        em.originals = &session.sources;
        em.omitted = &omitted;
        em.types = std::move(piece.spellings);
        spell_values(piece, em);
        print(em, program.tree, piece.syntax, arena);
        if (session.diag.stopped())
            return;
    }
}
} // namespace huc::stage

#include "clang/Basic/DiagnosticLex.h"
#include "clang/Basic/DiagnosticOptions.h"
#include "clang/Basic/TargetInfo.h"
#include "clang/Driver/CreateInvocationFromArgs.h"
#include "clang/Frontend/CompilerInvocation.h"
#include "clang/Frontend/MultiplexConsumer.h"
#include "clang/Internal.h"
#include "clang/Lex/Lexer.h"
#include "clang/Lex/PPCallbacks.h"
#include "clang/Lex/Preprocessor.h"
#include "clang/Lex/PreprocessorOptions.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/IR/Module.h"
#include "llvm/Support/CrashRecoveryContext.h"
#include "llvm/Support/Error.h"
#include "llvm/Support/SHA256.h"
#include "llvm/Support/SmallVectorMemoryBuffer.h"
#include "llvm/Support/TargetSelect.h"
#include <mutex>

namespace huc::foreign {
using namespace clang;

namespace {
struct Reporter final : DiagnosticConsumer {
    Diagnostics &diags;
    UnitState &u;
    Reporter(Diagnostics &d, UnitState &u) : diags(d), u(u) {}
    void HandleDiagnostic(DiagnosticsEngine::Level level, const clang::Diagnostic &info) override {
        DiagnosticConsumer::HandleDiagnostic(level, info);
        if (level < DiagnosticsEngine::Error)
            return;
        llvm::SmallString<192> text;
        info.FormatDiagnostic(text);
        Span span = u.location(info.getLocation());
        if (!span && !u.input.blocks.empty())
            span = u.input.blocks.front();
        std::string reason = text.str().str();
        if (info.hasSourceManager() && info.getLocation().isValid()) {
            auto p = info.getSourceManager().getPresumedLoc(info.getLocation());
            if (p.isValid() && !u.block(info.getLocation()))
                reason = std::string(p.getFilename()) + ":" + std::to_string(p.getLine()) + ": " +
                         reason;
        }
        if (info.getID() == clang::diag::warn_pp_ambiguous_macro ||
            info.getID() == clang::diag::ext_pp_macro_redef) {
            std::string macro;
            if (info.getNumArgs() && info.getArgKind(0) == DiagnosticsEngine::ak_identifierinfo)
                macro = info.getArgIdentifier(0)->getName().str();
            else if (auto begin = reason.find('\''); begin != reason.npos)
                macro = reason.substr(begin + 1, reason.find('\'', begin + 1) - begin - 1);
            diags.report(D::err_c_macro_conflict, span, {macro}).explain(reason);
        } else
            diags.report(D::err_c_block, span, {std::move(reason)});
    }
};

struct Callbacks final : PPCallbacks {
    Session::Impl &s;
    UnitState &u;
    Callbacks(Session::Impl &s, UnitState &u) : s(s), u(u) {}
    void record(OptionalFileEntryRef file) {
        if (!file)
            return;
        auto path = file->getName().str();
        if (u.blocks.contains(path) || path.starts_with(u.stem))
            return;
        auto &files = u.dependency.files;
        if (std::any_of(files.begin(), files.end(), [&](auto &x) { return x.path == path; }))
            return;
        if (auto buf = s.fs->getBufferForFile(path))
            files.push_back({path, Session::digest((*buf)->getBuffer())});
    }
    void InclusionDirective(SourceLocation loc, const Token &token, StringRef, bool,
                            CharSourceRange, OptionalFileEntryRef file, StringRef, StringRef,
                            const clang::Module *, bool, SrcMgr::CharacteristicKind) override {
        if (token.getIdentifierInfo() && token.getIdentifierInfo()->getName() == "import" &&
            u.block(loc))
            s.diagnostics.report(D::err_c_module_import, u.location(loc), {"#import"});
        record(file);
    }
    void moduleImport(SourceLocation loc, ModuleIdPath, const clang::Module *) override {
        if (u.block(loc))
            s.diagnostics.report(D::err_c_module_import, u.location(loc),
                                 {"#pragma clang module import"});
    }
    void EmbedDirective(SourceLocation, StringRef, bool, OptionalFileEntryRef file,
                        const LexEmbedParametersResult &) override {
        record(file);
    }
    void query(StringRef prefix, StringRef name, bool angled, OptionalFileEntryRef file) {
        u.dependency.queries.push_back(
            {prefix.str() + (angled ? "<" : "\"") + name.str(), file ? file->getName().str() : ""});
    }
    void HasInclude(SourceLocation, StringRef name, bool angled, OptionalFileEntryRef file,
                    SrcMgr::CharacteristicKind) override {
        query("include", name, angled, file);
    }
    void HasEmbed(SourceLocation, StringRef name, bool angled, OptionalFileEntryRef file) override {
        query("embed", name, angled, file);
    }
    void MacroDefined(const Token &t, const MacroDirective *) override {
        if (auto *id = t.getIdentifierInfo())
            u.macros[id->getName().str()].emplace_back(u.block(t.getLocation()), true);
    }
    void MacroUndefined(const Token &t, const MacroDefinition &, const MacroDirective *) override {
        if (auto *id = t.getIdentifierInfo())
            u.macros[id->getName().str()].emplace_back(u.block(t.getLocation()), false);
    }
};

// Keep the CodeGenerator alive after Clang's semantic end of unit. HUC can
// still request symbols from static definitions during subsequent lowering.
struct Consumer final : ASTConsumer {
    UnitState &u;
    Diagnostics &diag;
    Consumer(UnitState &u, Diagnostics &diag) : u(u), diag(diag) {}
    void Initialize(ASTContext &ctx) override {
        if (u.generator)
            u.generator->Initialize(ctx);
    }
    bool HandleTopLevelDecl(DeclGroupRef group) override {
        for (auto *d : group) {
            // Passing the import itself to CodeGen replays the module's
            // initializers, including definitions of external C globals.
            if (auto *imp = llvm::dyn_cast<ImportDecl>(d)) {
                if (u.generator)
                    for (auto *init :
                         u.ci->getASTContext().getModuleInitializers(imp->getImportedModule()))
                        if (auto *v = llvm::dyn_cast<VarDecl>(init);
                            v && !v->isExternallyVisible()) {
                            u.generator->HandleTopLevelDecl(DeclGroupRef(v));
                            if (v->isThisDeclarationADefinition() == VarDecl::TentativeDefinition &&
                                v->getActingDefinition() == v)
                                u.generator->CompleteTentativeDefinition(v);
                        }
                continue;
            }
            if (d->isFromASTFile()) {
                HandleInterestingDecl(DeclGroupRef(d));
                continue;
            }
            auto first = u.block(d->getBeginLoc()), last = u.block(d->getEndLoc());
            auto *function = llvm::dyn_cast<FunctionDecl>(d);
            bool needs_semi = !function || !function->doesThisDeclarationHaveABody();
            if ((first && last && first != last) ||
                (needs_semi && u.split_semi.contains(d->getEndLoc().getRawEncoding())))
                diag.report(D::err_c_block, u.location(d->getBeginLoc()),
                            {"a declaration crosses C blocks"});
            u.record(d);
            if (u.generator && !u.generator->HandleTopLevelDecl(DeclGroupRef(d)))
                return false;
        }
        return true;
    }
    void HandleInterestingDecl(DeclGroupRef group) override {
        // Importers can emit their own internal definitions. External
        // definitions, including externally visible inline bodies, belong to
        // the owning module. A reference still creates an LLVM declaration.
        if (!u.generator)
            return;
        for (auto *d : group) {
            if (llvm::isa<ImportDecl>(d))
                continue;
            if (auto *n = llvm::dyn_cast<NamedDecl>(d);
                n && d->isFromASTFile() && n->isExternallyVisible())
                continue;
            u.generator->HandleInterestingDecl(DeclGroupRef(d));
        }
    }
    void HandleTagDeclDefinition(TagDecl *tag) override {
        u.record(tag);
        if (u.generator)
            u.generator->HandleTagDeclDefinition(tag);
    }
    void CompleteTentativeDefinition(VarDecl *v) override {
        if (v->isFromASTFile()) {
            if (u.generator && !v->isExternallyVisible())
                u.generator->CompleteTentativeDefinition(v);
            return;
        }
        u.record(v, true);
        if (u.generator)
            u.generator->CompleteTentativeDefinition(v);
    }
    void HandleInlineFunctionDefinition(FunctionDecl *f) override {
        if (u.generator && !f->isFromASTFile())
            u.generator->HandleInlineFunctionDefinition(f);
    }
};

// The serialized interface of a unit contains declarations for externally
// defined C functions. Keep bodies in the owner's AST and joined IR only.
// Clang would otherwise compare unrelated private function definitions
// when reading PCMs transitively (e.g. one C name with two asm labels).
// Internal helpers and optimization-only inline bodies must remain in
// the PCM: each consumer can still generate its own copy of those.
class ModuleConsumer final : public MultiplexConsumer {
  public:
    using MultiplexConsumer::MultiplexConsumer;
    // Sema and the consumers stay alive until the unit's action ends.
    // Only a later C importer needs the serialized view.
    void HandleTranslationUnit(ASTContext &) override {}

    void write(ASTContext &ctx) {
        std::vector<std::pair<FunctionDecl *, Stmt *>> bodies;
        auto restore = llvm::scope_exit([&] {
            for (auto [decl, body] : bodies)
                decl->setBody(body);
        });
        for (auto *d : ctx.getTranslationUnitDecl()->noload_decls()) {
            auto *fn = llvm::dyn_cast<FunctionDecl>(d);
            if (!fn || fn->isFromASTFile() || !fn->isExternallyVisible() ||
                !fn->doesThisDeclarationHaveABody())
                continue;
            if (fn->isInlineSpecified() && !fn->isInlineDefinitionExternallyVisible())
                continue;
            bodies.emplace_back(fn, fn->getBody());
            fn->setBody(nullptr);
        }
        MultiplexConsumer::HandleTranslationUnit(ctx);
    }
};
} // namespace

class UnitState::Action final : public GenerateModuleFromModuleMapAction {
    Session::Impl &s;
    UnitState &u;
    ModuleConsumer *writer = nullptr; // owned by Clang until EndSourceFile
    bool published = false;

  public:
    bool has_interface() const { return published; }

    bool ensure_interface() {
        if (published)
            return true;
        if (writer)
            writer->write(u.ci->getASTContext());
        if (!u.ci->getDiagnostics().hasErrorOccurred() && !u.pcm.empty()) {
            auto path = u.stem + ".pcm";
            published = s.memory->addFile(
                path, 0, std::make_unique<llvm::SmallVectorMemoryBuffer>(std::move(u.pcm), path));
        }
        if (!published && !s.diagnostics.stopped())
            s.diagnostics.report(D::err_c_frontend, u.input.blocks.front(), {u.input.name});
        return published;
    }

    Action(Session::Impl &s, UnitState &u)
        : GenerateModuleFromModuleMapAction(std::make_unique<llvm::raw_svector_ostream>(u.pcm)),
          s(s), u(u) {}
    std::unique_ptr<ASTConsumer> CreateASTConsumer(CompilerInstance &ci, StringRef file) override {
        auto sinks = CreateMultiplexConsumer(ci, file);
        ci.getPreprocessor().addPPCallbacks(std::make_unique<Callbacks>(s, u));
        // Decl::getEndLoc() often excludes the semicolon. Track a final
        // semicolon delivered as the first token of a different block.
        ci.getPreprocessor().setTokenWatcher([this](const clang::Token &t) {
            auto loc = t.getLocation();
            if (t.is(tok::semi) && u.last_token.isValid()) {
                auto first = u.block(u.last_token), last = u.block(loc);
                if (first && last && first != last)
                    u.split_semi.insert(u.last_token.getRawEncoding());
            }
            u.last_token = loc;
        });
        if (s.options.emit)
            u.generator = CreateLLVMCodeGen(ci, u.input.name, s.context);
        sinks.emplace_back(std::make_unique<Consumer>(u, s.diagnostics));
        auto consumer = std::make_unique<ModuleConsumer>(std::move(sinks));
        writer = consumer.get();
        return consumer;
    }
};

std::string Session::digest(std::string_view bytes) {
    llvm::SHA256 hash;
    hash.update(llvm::StringRef(bytes));
    return llvm::toHex(hash.final(), true);
}

Session::Impl::Impl(Sources &s, Diagnostics &d, Options o)
    : sources(s), diagnostics(d), options(std::move(o)) {
    static std::once_flag init;
    std::call_once(init, [] {
        llvm::InitializeNativeTarget();
        llvm::InitializeNativeTargetAsmParser();
        llvm::InitializeNativeTargetAsmPrinter();
        llvm::CrashRecoveryContext::Enable();
    });
    memory = llvm::makeIntrusiveRefCnt<llvm::vfs::InMemoryFileSystem>();
    fs = llvm::makeIntrusiveRefCnt<llvm::vfs::OverlayFileSystem>(llvm::vfs::getRealFileSystem());
    fs->pushOverlay(memory);
    for (auto &[name, data] : s.overlays())
        file(name.string(), data);
}
void Session::Impl::file(const std::string &path, llvm::StringRef text) {
    memory->addFile(path, 0, llvm::MemoryBuffer::getMemBufferCopy(text, path));
}

std::vector<UnitId> Session::Impl::imports(const UnitState &u) const {
    std::vector<UnitId> result;
    std::set<UnitId> seen;
    auto visit = [&](auto &&visit, UnitId id) -> void {
        if (!seen.insert(id).second)
            return;
        for (auto &dep : unit(id).input.imports)
            if (dep.reexport)
                visit(visit, dep.unit);
        result.push_back(id);
    };
    for (auto &dep : u.input.imports)
        visit(visit, dep.unit);
    return result;
}

bool Session::Impl::build(UnitState &u) {
    auto dir = Sources::normalize(u.input.directory);
    u.module = "HUC_" + std::to_string(u.id.index);
    u.stem = (dir / (".__huc_" + u.module)).string();
    u.dependency.module = u.input.name;
    u.dependency.directory = dir;
    const auto map = u.stem + ".modulemap", umbrella = u.stem + ".h";
    std::string content;
    for (auto dep : imports(u)) {
        auto &prev = unit(dep);
        if (!prev.loaded)
            return false;
        // A HUC-only wrapper has no C tokens to preprocess. Importing
        // PCMs here would expose private dependencies to the AST reader
        // of unrelated consumers. HUC lookup uses the recorded facts.
        if (!u.input.blocks.empty() && !prev.input.blocks.empty()) {
            if (!prev.action->ensure_interface())
                return false;
            content += "#pragma clang module import " + prev.module + "\n";
        }
    }
    for (auto &dep : u.input.imports)
        u.dependency.imports.push_back({unit(dep.unit).input.name, dep.reexport});
    // The first unit supplies target layout, keywords and ABI information
    // even in a program entirely written in HUC. Further HUC-only units
    // need their identity and import edges, but have no C to parse, emit
    // or export. The configuration is common to the entire session.
    if (u.input.blocks.empty() && u.id.index != 0) {
        auto &target = *units.front();
        if (!target.loaded)
            return false;
        u.dependency.configuration = target.dependency.configuration;
        return true;
    }
    for (auto span : u.input.blocks) {
        auto &src = sources[span.file];
        auto index = static_cast<unsigned>(u.blocks.size() + 1);
        auto name = u.stem + "_" + std::to_string(index) + ".h";
        auto loc = src.locate(span.begin);
        std::string prefix =
            "#line " + std::to_string(loc.line) + " \"" + src.logical_name + "\"\n";
        u.prefix.push_back(prefix.size());
        file(name, prefix + std::string(sources.text(span)) + "\n");
        u.blocks.emplace(name, index);
        content += "#include \"" + name + "\"\n";
    }
    file(umbrella, content);
    file(map, "module " + u.module + " { header \"" + umbrella + "\" }\n");

    std::vector<std::string> args = {HUC_CLANG_PATH,
                                     "--target=" + options.target.triple,
                                     "-march=" + options.target.cpu,
                                     "-resource-dir",
                                     HUC_RESOURCE_PATH,
                                     "-std=c23",
                                     "-x",
                                     "c",
                                     "-fsyntax-only",
                                     "-Xclang",
                                     "-emit-module",
                                     "-fmodules",
                                     "-fno-implicit-modules",
                                     "-fno-implicit-module-maps",
                                     "-fmodule-name=" + u.module,
                                     "-fmodule-map-file=" + map,
                                     "-Werror=undefined-internal",
                                     "-Werror=macro-redefined",
                                     "-Werror=ambiguous-macro",
                                     "-O" + std::to_string(static_cast<int>(options.optimization))};
    for (auto &inc : options.settings.include_paths)
        args.push_back("-I" + inc.string());
    for (auto &def : options.settings.definitions)
        args.push_back("-D" + def);
    if (!options.settings.sysroot.empty())
        args.push_back("--sysroot=" + options.settings.sysroot.string());
    if (options.debug)
        args.push_back("-g");
    for (auto &prior : units) {
        if (prior.get() == &u)
            break;
        if (!prior->action || !prior->action->has_interface())
            continue;
        args.push_back("-fmodule-file=" + prior->module + "=" + prior->stem + ".pcm");
        args.push_back("-fmodule-map-file=" + prior->stem + ".modulemap");
    }
    args.push_back(map);
    std::vector<const char *> argv;
    for (auto &a : args)
        argv.push_back(a.c_str());
    DiagnosticOptions dopts;
    Reporter driver_diags(diagnostics, u);
    CreateInvocationOptions setup;
    setup.VFS = fs;
    setup.Diags = CompilerInstance::createDiagnostics(*fs, dopts, &driver_diags, false);
    auto inv = createInvocation(argv, setup);
    if (!inv)
        return false;
    inv->getPreprocessorOpts().SourceDateEpoch = options.epoch;
    inv->getFrontendOpts().DisableFree = false;
    inv->getFrontendOpts().OutputFile = u.stem + ".pcm";
    auto &ci = *(u.ci = std::make_unique<CompilerInstance>(std::move(inv)));
    ci.setVirtualFileSystem(fs);
    ci.createDiagnostics(new Reporter(diagnostics, u));
    auto &act = *(u.action = std::make_unique<UnitState::Action>(*this, u));
    if (!act.PrepareToExecute(ci) || !ci.createTarget())
        return false;
    if (!act.BeginSourceFile(ci, ci.getFrontendOpts().Inputs.front()))
        return false;
    u.started = true;
    if (auto err = act.Execute()) {
        diagnostics.report(D::err_c_frontend, {}, {u.input.name})
            .explain(llvm::toString(std::move(err)));
        return false;
    }
    if (ci.getDiagnostics().hasErrorOccurred())
        return false;
    record_linkage(u);
    u.dependency.configuration = configuration_key(ci);
    return true;
}

Session::Session(Sources &s, Diagnostics &d, Options options)
    : impl_(std::make_unique<Impl>(s, d, std::move(options))) {
}
Session::~Session() = default;
void UnitState::finish() {
    if (started) {
        started = false;
        action->EndSourceFile();
    }
}
UnitState::~UnitState() {
    finish();
}
UnitId Session::parse(Unit unit) {
    auto &s = *impl_;
    auto &u = *s.units.emplace_back(std::make_unique<UnitState>());
    u.input = std::move(unit);
    u.id = {static_cast<uint32_t>(s.units.size() - 1)};
    llvm::CrashRecoveryContext recovery;
    if (!recovery.RunSafely([&] { u.loaded = s.build(u); })) {
        u.started = false;
        u.loaded = false;
    }
    if (!u.loaded && !s.diagnostics.stopped()) {
        auto where = u.input.blocks.empty() ? Span{} : u.input.blocks.front();
        s.diagnostics.report(D::err_c_frontend, where, {u.input.name});
    }
    return u.id;
}
const Type &Session::type(TypeId id) const {
    return impl_->types[id];
}
const Decl &Session::decl(DeclId id) const {
    return impl_->decls[id];
}
const Dependency &Session::dependencies(UnitId id) const {
    return impl_->unit(id).dependency;
}
size_t Session::unit_count() const {
    return impl_->units.size();
}
} // namespace huc::foreign

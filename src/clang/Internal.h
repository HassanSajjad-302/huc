#pragma once
#include "huc/clang/Interop.h"
#include "clang/AST/Decl.h"
#include "clang/CodeGen/ModuleBuilder.h"
#include "clang/Frontend/CompilerInstance.h"
#include "clang/Frontend/FrontendActions.h"
#include "llvm/IR/LLVMContext.h"
#include "llvm/Support/VirtualFileSystem.h"
#include <map>
#include <set>
#include <unordered_map>

namespace huc::foreign {
std::string configuration_key(clang::CompilerInstance &ci);
struct Fact {
    const clang::NamedDecl *decl;
    clang::QualType type;
    uint32_t block;
};
struct UnitState {
    Unit input;
    UnitId id;
    std::string module;
    std::string stem;
    Dependency dependency;
    std::vector<unsigned> prefix;
    std::map<std::string, uint32_t, std::less<>> blocks;
    llvm::SmallVector<char, 0> pcm;
    std::unique_ptr<clang::CompilerInstance> ci;
    std::unique_ptr<clang::FrontendAction> action;
    std::unique_ptr<clang::CodeGenerator> generator;
    bool started = false;
    bool loaded = false;
    clang::SourceLocation last_token;
    std::set<unsigned> split_semi;
    std::map<std::string, std::vector<Fact>, std::less<>> facts;
    std::unordered_map<const clang::TagDecl *, uint32_t> definitions;
    std::unordered_map<const void *, TypeId> types;
    std::map<std::string, std::string> exported;
    std::map<std::string, std::vector<std::pair<uint32_t, bool>>, std::less<>> macros;
    std::map<const clang::TagDecl *, std::string> identities;
    std::map<std::string, uint32_t, std::less<>> complete_tags;

    unsigned block(clang::SourceLocation loc) const;
    Span location(clang::SourceLocation loc) const;
    void record(clang::Decl *decl, bool final = false);
    void finish();
    ~UnitState();
};

struct CppType {
    UnitState *unit;
    clang::QualType type;
};
struct Session::Impl {
    Sources &sources;
    Diagnostics &diagnostics;
    Options options;
    llvm::LLVMContext context;
    llvm::IntrusiveRefCntPtr<llvm::vfs::InMemoryFileSystem> memory;
    llvm::IntrusiveRefCntPtr<llvm::vfs::OverlayFileSystem> fs;
    std::vector<std::unique_ptr<UnitState>> units;
    Table<TypeId, Type> types;
    std::vector<CppType> raw_types;
    Table<DeclId, Decl> decls;
    std::vector<const clang::NamedDecl *> raw_decls;
    std::vector<Span> asm_locations;
    std::map<std::string, CppType, std::less<>> record_definitions;

    Impl(Sources &, Diagnostics &, Options);
    UnitState &unit(UnitId id) const { return *units.at(id.index); }
    TypeId convert(UnitState &u, clang::QualType type);
    bool build(UnitState &u);
    void file(const std::string &path, llvm::StringRef text);
    std::vector<UnitId> imports(const UnitState &unit) const;
};
} // namespace huc::foreign

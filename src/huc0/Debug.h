#pragma once
#include "huc/front/Mir.h"
#include "llvm/IR/DIBuilder.h"

namespace huc::backend {
class CodeGen;

// The debugger consumes ABI layout and lexical ranges directly. Runtime
// source intrinsics and the source map continue to use logical module names.
class DebugInfo {
  public:
    explicit DebugInfo(CodeGen &);
    void begin(llvm::Function *, const mir::Body &);
    void variable(llvm::Value *address, const mir::Place &, unsigned argument, llvm::BasicBlock *);
    llvm::DebugLoc location(Span);
    llvm::DebugLoc entry(llvm::Function *);
    void finish();

  private:
    struct Scope {
        Span range;
        llvm::DILocalScope *context;
    };
    CodeGen &cg;
    llvm::DIBuilder builder;
    llvm::DICompileUnit *unit;
    llvm::DISubprogram *current = nullptr;
    std::map<front::TypeId, llvm::DIType *> types;
    std::map<FileId, llvm::DIFile *> files;
    std::vector<front::TypeId> records;
    void complete_record(front::TypeId);
    std::vector<Scope> scopes;
    llvm::DIFile *file(FileId);
    llvm::DIType *type(front::TypeId);
    llvm::DISubroutineType *signature(const front::Signature &);
    llvm::DILocalScope *scope(Span);
    LineColumn position(Span) const;
    void walk(syntax::StmtId, llvm::DILocalScope *);
};
} // namespace huc::backend

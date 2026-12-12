#pragma once
// Private to the C adapter and the LLVM backend.
#include "huc/clang/Interop.h"

namespace llvm {
class LLVMContext;
class Module;
class GlobalValue;
class Function;
class Type;
class DataLayout;
class AttributeList;
} // namespace llvm
namespace huc::foreign {
enum class Pass { Ignore, Direct, Extend, Indirect, Unsupported };
struct Passing {
    Pass kind;
    llvm::Type *coerce = nullptr;
    unsigned offset = 0;
    unsigned alignment = 1;
    bool flatten = false;
    bool sign = false;
    bool byval = false;
};
struct Abi {
    Passing result;
    std::vector<Passing> args;
    bool variadic = false;
};

class Bridge {
  public:
    explicit Bridge(Session &s) : session_(s) {}
    llvm::LLVMContext &context();
    const llvm::DataLayout &layout();
    std::string triple();
    void defaults(llvm::Function &fn);
    llvm::GlobalValue *reference(DeclId, llvm::Module &target);
    llvm::Type *storage(TypeId);
    Abi classify(TypeId signature, std::span<const TypeId> variadic = {});
    bool link(llvm::Module &target);
    Span decode_location(unsigned cookie);

  private:
    Session &session_;
};
} // namespace huc::foreign

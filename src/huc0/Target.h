#pragma once
#include "clang/Backend.h"
namespace llvm {
class TargetMachine;
}
namespace huc::backend {
class Target {
  public:
    Target(foreign::Bridge &foreign, Diagnostics &diagnostics, const TargetConfig &config,
           OptimizationLevel level);
    ~Target();
    bool optimize(llvm::Module &);
    std::string object(llvm::Module &);
    static void verify(const llvm::Module &, std::string_view stage);

  private:
    foreign::Bridge &foreign_;
    Diagnostics &diagnostics_;
    OptimizationLevel level_;
    std::unique_ptr<llvm::TargetMachine> machine_;
};
} // namespace huc::backend

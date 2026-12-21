#include "huc0/Target.h"
#include "llvm/IR/DiagnosticInfo.h"
#include "llvm/IR/DiagnosticPrinter.h"
#include "llvm/IR/LegacyPassManager.h"
#include "llvm/IR/Verifier.h"
#include "llvm/MC/TargetRegistry.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Target/TargetMachine.h"
#include "llvm/Transforms/IPO/ArgumentPromotion.h"

namespace huc::backend {
Target::Target(foreign::Bridge &foreign, Diagnostics &diagnostics, const TargetConfig &config,
               OptimizationLevel level)
    : foreign_(foreign), diagnostics_(diagnostics), level_(level) {
    auto &context = foreign.context();
    context.setDiagnosticHandlerCallBack(
        [](const llvm::DiagnosticInfo *diagnostic, void *opaque) {
            const auto &info = *diagnostic;
            if (info.getSeverity() != llvm::DS_Error)
                return;
            auto &self = *static_cast<Target *>(opaque);
            unsigned cookie = 0;
            if (auto *msg = llvm::dyn_cast<llvm::DiagnosticInfoInlineAsm>(&info))
                cookie = msg->getLocCookie();
            if (auto *msg = llvm::dyn_cast<llvm::DiagnosticInfoSrcMgr>(&info))
                cookie = msg->getLocCookie();
            if (auto *msg = llvm::dyn_cast<llvm::DiagnosticInfoDontCall>(&info))
                cookie = msg->getLocCookie();
            std::string reason;
            llvm::raw_string_ostream stream(reason);
            llvm::DiagnosticPrinterRawOStream print(stream);
            info.print(print);
            self.diagnostics_
                .report(D::err_code_generation, self.foreign_.decode_location(cookie),
                        {cookie ? "C block" : "translation unit", self.foreign_.triple()})
                .explain(std::move(reason));
        },
        this);
    llvm::Triple triple(foreign.triple());
    std::string error;
    auto *target = llvm::TargetRegistry::lookupTarget(triple, error);
    if (!target) {
        diagnostics.report(D::err_unsupported, {}, {"target", config.triple}).explain(error);
        return;
    }
    llvm::TargetOptions options;
    options.AllowFPOpFusion = llvm::FPOpFusion::Strict;
    machine_.reset(target->createTargetMachine(triple, config.cpu, "", options, llvm::Reloc::PIC_,
                                               std::nullopt,
                                               static_cast<llvm::CodeGenOptLevel>(level)));
    if (!machine_ || machine_->createDataLayout() != foreign.layout())
        diagnostics.report(D::err_target_layout, {}, {"LLVM and Clang", config.triple});
}
Target::~Target() {
    foreign_.context().setDiagnosticHandlerCallBack(nullptr, nullptr);
}
void Target::verify(const llvm::Module &m, std::string_view stage) {
    std::string message;
    llvm::raw_string_ostream text(message);
    if (llvm::verifyModule(m, &text))
        throw CompilerError(std::string(stage), message);
}
bool Target::optimize(llvm::Module &m) {
    if (diagnostics_.failed())
        return false;
    verify(m, "LLVM input");
    llvm::LoopAnalysisManager loops;
    llvm::FunctionAnalysisManager functions;
    llvm::CGSCCAnalysisManager components;
    llvm::ModuleAnalysisManager modules;
    // The default loop vectorizer does not cover straight-line operations
    // such as the scalar multiplies left after unrolling a small loop.
    llvm::PipelineTuningOptions tuning;
    tuning.SLPVectorization = level_ >= OptimizationLevel::O2;
    if (level_ == OptimizationLevel::O1) {
        tuning.LoopVectorization = false;
        tuning.LoopUnrolling = false;
        tuning.LoopInterleaving = false;
    }
    llvm::PassBuilder builder(machine_.get(), tuning);
    // Promote eligible private calls before function simplification so
    // unused fields and forwarded results can disappear. O3 already does it.
    builder.registerCGSCCOptimizerLateEPCallback(
        [](llvm::CGSCCPassManager &passes, llvm::OptimizationLevel level) {
            if (level == llvm::OptimizationLevel::O2)
                passes.addPass(llvm::ArgumentPromotionPass());
        });
    builder.registerLoopAnalyses(loops);
    builder.registerFunctionAnalyses(functions);
    builder.registerCGSCCAnalyses(components);
    builder.registerModuleAnalyses(modules);
    builder.crossRegisterProxies(loops, functions, components, modules);
    static constexpr llvm::OptimizationLevel levels[] = {
        llvm::OptimizationLevel::O0, llvm::OptimizationLevel::O1, llvm::OptimizationLevel::O2,
        llvm::OptimizationLevel::O3};
    auto level = levels[static_cast<unsigned>(level_)];
    auto pipeline = level_ == OptimizationLevel::O0 ? builder.buildO0DefaultPipeline(level)
                                                    : builder.buildPerModuleDefaultPipeline(level);
    pipeline.run(m, modules);
    if (diagnostics_.failed())
        return false;
    verify(m, "LLVM output");
    return true;
}
std::string Target::object(llvm::Module &m) {
    if (diagnostics_.failed())
        return {};
    llvm::SmallVector<char, 0> bytes;
    llvm::raw_svector_ostream out(bytes);
    llvm::legacy::PassManager passes;
    if (machine_->addPassesToEmitFile(passes, out, nullptr, llvm::CodeGenFileType::ObjectFile))
        throw CompilerError("object emission", "target cannot emit objects");
    passes.run(m);
    return diagnostics_.failed() ? "" : std::string(bytes.data(), bytes.size());
}
} // namespace huc::backend

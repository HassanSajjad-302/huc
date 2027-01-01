#include "clang/AST/GlobalDecl.h"
#include "clang/Backend.h"
#include "clang/Basic/TargetInfo.h"
#include "clang/CodeGen/CGFunctionInfo.h"
#include "clang/CodeGen/CodeGenABITypes.h"
#include "clang/Internal.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Module.h"
#include "llvm/Linker/Linker.h"

namespace huc::foreign {
using namespace clang;

llvm::LLVMContext &Bridge::context() {
    return session_.impl_->context;
}
const llvm::DataLayout &Bridge::layout() {
    return session_.impl_->units.front()->generator->GetModule()->getDataLayout();
}
std::string Bridge::triple() {
    return session_.impl_->units.front()->ci->getTarget().getTriple().str();
}
void Bridge::defaults(llvm::Function &fn) {
    llvm::AttrBuilder attrs(context());
    CodeGen::addDefaultFunctionDefinitionAttributes(session_.impl_->units.front()->generator->CGM(),
                                                    attrs);
    fn.addFnAttrs(attrs);
}

llvm::GlobalValue *Bridge::reference(DeclId id, llvm::Module &target) {
    auto &s = *session_.impl_;
    auto &decl = s.decls[id];
    auto &u = s.unit(decl.unit);
    auto *nd = s.raw_decls.at(id.index);
    auto &generator = *u.generator;
    auto *value = generator.GetAddrOfGlobal(GlobalDecl(llvm::cast<ValueDecl>(nd)), false);
    auto *global = llvm::dyn_cast<llvm::GlobalValue>(value->stripPointerCasts());
    if (!global)
        throw CompilerError("Clang IR", "expected a global symbol", decl.span);
    // Leave Clang's names intact until deferred emission has looked them up.
    std::string name = global->getName().str();
    if (!nd->isExternallyVisible()) {
        auto [i, added] = u.exported.try_emplace(name, "__huc.foreign." + u.module + "." + name);
        name = i->second;
    }
    const auto linkage =
        decl.weak ? llvm::GlobalValue::ExternalWeakLinkage : llvm::GlobalValue::ExternalLinkage;
    if (auto *existing = target.getNamedValue(name)) {
        // One strong declaration makes the symbol required.
        if (existing->hasExternalWeakLinkage())
            existing->setLinkage(linkage);
        return existing;
    }
    // Clang can return an alias here. Declare the alias by its own
    // type and name. Its target can have different attributes.
    if (auto *type = llvm::dyn_cast<llvm::FunctionType>(global->getValueType())) {
        auto *local = llvm::Function::Create(type, linkage, name, target);
        if (auto *fn = llvm::dyn_cast<llvm::Function>(global)) {
            local->setCallingConv(fn->getCallingConv());
            local->setAttributes(fn->getAttributes());
        }
        return local;
    }
    auto *var = llvm::dyn_cast<llvm::GlobalVariable>(global);
    return new llvm::GlobalVariable(target, global->getValueType(), var && var->isConstant(),
                                    linkage, nullptr, name, nullptr, global->getThreadLocalMode(),
                                    global->getAddressSpace());
}

namespace {
Passing passing(const CodeGen::ABIArgInfo &info) {
    if (info.isIgnore())
        return {Pass::Ignore};
    if (info.isDirect() || info.isExtend())
        return {info.isExtend() ? Pass::Extend : Pass::Direct,
                info.getCoerceToType(),
                info.getDirectOffset(),
                1,
                info.isDirect() && info.getCanBeFlattened(),
                info.isExtend() && info.isSignExt()};
    if (info.isIndirect())
        return {Pass::Indirect,
                nullptr,
                0,
                static_cast<unsigned>(info.getIndirectAlign().getQuantity()),
                false,
                false,
                info.getIndirectByVal()};
    return {Pass::Unsupported};
}
} // namespace

llvm::Type *Bridge::storage(TypeId id) {
    auto [unit, q] = session_.impl_->raw_types.at(id.index);
    return CodeGen::convertTypeForMemory(unit->generator->CGM(), q);
}

Abi Bridge::classify(TypeId type, std::span<const TypeId> variadic) {
    auto &s = *session_.impl_;
    auto [unit, q] = s.raw_types.at(type.index);
    auto &ctx = unit->ci->getASTContext();
    CanQual<FunctionProtoType> proto = ctx.getCanonicalType(q).getAs<FunctionProtoType>();
    if (!proto)
        return {{Pass::Unsupported}};
    llvm::SmallVector<CanQualType, 8> args;
    for (auto p : q->getAs<FunctionProtoType>()->param_types())
        args.push_back(ctx.getCanonicalType(p));
    for (auto id : variadic)
        args.push_back(ctx.getCanonicalType(s.raw_types.at(id.index).type));
    const auto &info =
        variadic.empty()
            ? CodeGen::arrangeFreeFunctionType(unit->generator->CGM(), proto)
            : CodeGen::arrangeFreeFunctionCall(
                  unit->generator->CGM(), ctx.getCanonicalType(proto->getReturnType()), args,
                  proto->getExtInfo(), CodeGen::RequiredArgs::forPrototype(proto));
    Abi abi{passing(info.getReturnInfo())};
    abi.variadic = proto->isVariadic();
    for (auto &arg : info.arguments())
        abi.args.push_back(passing(arg.info));
    return abi;
}

Span Bridge::decode_location(unsigned cookie) {
    auto &positions = session_.impl_->asm_locations;
    return cookie && cookie <= positions.size() ? positions[cookie - 1] : Span{};
}

bool Bridge::link(llvm::Module &target) {
    auto &s = *session_.impl_;
    std::vector<std::string> restore;
    for (auto &unit : s.units) {
        auto &u = *unit;
        if (!u.ci)
            continue;
        auto &gen = *u.generator;
        gen.HandleTranslationUnit(u.ci->getASTContext());
        auto m = gen.ReleaseModule();
        if (!m || u.ci->getDiagnostics().hasErrorOccurred())
            return false;
        if (m->getDataLayout() != target.getDataLayout() ||
            m->getTargetTriple() != target.getTargetTriple())
            throw CompilerError("link", "C and HUC target descriptions differ");
        // A reference from a C body can be the only strong use. Give
        // every declaration the same binding before merging the modules.
        for (auto &global : m->global_values()) {
            if (!global.isDeclaration())
                continue;
            auto name = llvm::GlobalValue::dropLLVMManglingEscape(global.getName());
            if (auto it = s.linkage.find(std::string_view(name)); it != s.linkage.end())
                global.setLinkage(it->second.optional ? llvm::GlobalValue::ExternalWeakLinkage
                                                      : llvm::GlobalValue::ExternalLinkage);
        }
        for (auto &[original, name] : u.exported) {
            auto *value = m->getNamedValue(original);
            if (!value || value->isDeclaration()) {
                s.diagnostics.report(D::err_c_static_definition, {}, {name});
                return false;
            }
            value->setName(name);
            value->setLinkage(llvm::GlobalValue::ExternalLinkage);
            restore.push_back(name);
        }
        for (auto &f : *m)
            for (auto &bb : f)
                for (auto &ins : bb) {
                    auto *metadata = ins.getMetadata("srcloc");
                    if (!metadata)
                        continue;
                    llvm::SmallVector<llvm::Metadata *, 4> encoded;
                    for (auto &entry : metadata->operands()) {
                        auto *val = llvm::mdconst::dyn_extract<llvm::ConstantInt>(entry);
                        if (!val) {
                            encoded.push_back(entry);
                            continue;
                        }
                        auto loc = SourceLocation::getFromRawEncoding(val->getZExtValue());
                        s.asm_locations.push_back(u.location(loc));
                        encoded.push_back(llvm::ConstantAsMetadata::get(
                            llvm::ConstantInt::get(val->getType(), s.asm_locations.size())));
                    }
                    ins.setMetadata("srcloc", llvm::MDNode::get(context(), encoded));
                }
        if (llvm::Linker::linkModules(target, std::move(m))) {
            s.diagnostics.report(D::err_c_frontend, {}, {u.input.name})
                .explain("conflicting definitions while joining C units");
            return false;
        }
    }
    for (auto &name : restore)
        if (auto *symbol = target.getNamedValue(name))
            symbol->setLinkage(llvm::GlobalValue::InternalLinkage);
    return true;
}
} // namespace huc::foreign

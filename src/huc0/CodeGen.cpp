#include "huc0/CodeGen.h"
#include "llvm/Bitcode/BitcodeWriter.h"
#include "llvm/IR/Intrinsics.h"
#include "llvm/Support/raw_ostream.h"

namespace huc::backend {
using llvm::GlobalValue;
using llvm::GlobalVariable;
using mir::Role;
using Linkage = llvm::GlobalValue::LinkageTypes;

CodeGen::CodeGen(Program &p, foreign::Session &c, const Sources &s, Diagnostics &d, Options options)
    : p(p), types(p.types), c(c), sources(s), d(d), options(std::move(options)), bridge(c),
      ctx(bridge.context()), module(p.graph.root_name, ctx),
      target(bridge, d, this->options.target, this->options.level) {
    module.setTargetTriple(llvm::Triple(bridge.triple()));
    module.setDataLayout(bridge.layout());
    module.setSourceFileName(sources[p.graph.modules[p.graph.root].syntax.id].logical_name);
}
std::string CodeGen::mangle(SymbolId id) const {
    auto &sym = p.symbols[id];
    if (sym.attrs.exported)
        return sym.name;
    return "__huc." + sym.qualified;
}
Function *CodeGen::function(SymbolId id) {
    if (auto it = functions.find(id); it != functions.end())
        return it->second;
    auto &s = p.symbols[id];
    if (!s.foreign)
        throw CompilerError("LLVM declaration", "missing definition of " + s.name, s.span);
    return functions[id] = llvm::cast<Function>(bridge.reference(s.foreign, module));
}
GlobalVariable *CodeGen::global(SymbolId id) {
    if (auto it = globals.find(id); it != globals.end())
        return it->second;
    auto &s = p.symbols[id];
    if (!s.foreign)
        throw CompilerError("LLVM declaration", "missing global " + s.name, s.span);
    return globals[id] = llvm::cast<GlobalVariable>(bridge.reference(s.foreign, module));
}
bool CodeGen::fieldwise_init(SymbolId id) const {
    return id && p.symbols[id].attrs.fieldwise &&
           p.definition(id).kind == syntax::Decl::Constructor;
}

void CodeGen::declare(const mir::Unit &unit) {
    for (auto id : p.functions) {
        auto &s = p.symbols[id];
        auto &sig = signatures[id] = classify(s.type, id);
        if (d.failed())
            return;
        auto linkage = s.attrs.exported ? Linkage::ExternalLinkage : Linkage::InternalLinkage;
        auto *fn = Function::Create(sig.ir, linkage, mangle(id), module);
        functions[id] = fn;
        fn->setAttributes(sig.attrs);
        bridge.defaults(*fn);
        if (s.attrs.inline_) {
            fn->removeFnAttr(llvm::Attribute::OptimizeNone);
            fn->removeFnAttr(llvm::Attribute::NoInline);
            fn->addFnAttr(llvm::Attribute::AlwaysInline);
        }
        if (s.attrs.noinline)
            fn->addFnAttr(llvm::Attribute::NoInline);
        if (s.attrs.cold)
            fn->addFnAttr(llvm::Attribute::Cold);
        if (sig.return_type == front::never_type)
            fn->setDoesNotReturn();
        if (s.attrs.abstract) {
            llvm::IRBuilder<> ir(llvm::BasicBlock::Create(ctx, "abstract", fn));
            // Indirect dispatch into an abstract slot during construction
            // or destruction is a fatal runtime error. No unwinding occurs.
            auto message = "HUC0 fatal runtime error: abstract method " + s.qualified + "\n";
            auto write = module.getOrInsertFunction("write", ir.getInt64Ty(), ir.getInt32Ty(),
                                                    ir.getPtrTy(), ir.getInt64Ty());
            ir.CreateCall(write, {ir.getInt32(2), string(message), ir.getInt64(message.size())});
            auto terminate = module.getOrInsertFunction("_Exit", ir.getVoidTy(), ir.getInt32Ty());
            ir.CreateCall(terminate, {ir.getInt32(1)})->setDoesNotReturn();
            ir.CreateUnreachable();
        }
    }
    uint32_t index = 0;
    for (auto &s : p.symbols) {
        SymbolId id{index++};
        if (!s.foreign || s.kind != front::SymbolKind::Function)
            continue;
        auto &sig = signatures[id] = classify(s.type, id);
        if (d.failed())
            return;
        auto *actual = function(id);
        if (actual->getFunctionType() != sig.ir) {
            d.report(D::err_c_signature, s.span, {types[s.type].name, "the lowered C signature"});
            return;
        }
    }
    for (auto &body : unit.bodies) {
        if (body.role == Role::Function) {
            // Inspect the final body before emitting any caller, including
            // callers that precede the constructor in the source.
            if (body.blocks.size() == 1 && fieldwise_init(body.symbol)) {
                const auto &entry = body.blocks[mir::BlockId{0}];
                // A borrowed receiver can have entry and return checks
                // even when no initialization remains for the callee.
                auto self = body.params.front();
                bool empty = std::ranges::all_of(entry.instructions, [&](const auto &op) {
                    return op.dest == self && !op.flag_only &&
                           (op.code == mir::Code::Activate || op.code == mir::Code::Observe);
                });
                if (empty && entry.end.kind == mir::End::Return)
                    empty_fieldwise_inits.insert(body.symbol);
            }
            continue;
        }
        bool destroy = body.role == Role::Destructor;
        auto *type = llvm::FunctionType::get(
            llvm::Type::getVoidTy(ctx),
            destroy ? llvm::ArrayRef<llvm::Type *>{llvm::PointerType::getUnqual(ctx)}
                    : llvm::ArrayRef<llvm::Type *>{},
            false);
        auto name = destroy ? "__huc.destroy." + std::to_string(body.destroyed.index)
                    : body.role == Role::Startup ? "__huc.startup"
                                                 : "__huc.shutdown";
        auto *fn = Function::Create(type, Linkage::InternalLinkage, name, module);
        bridge.defaults(*fn);
        if (destroy)
            destructors[body.destroyed] = fn;
        else if (body.role == Role::Startup)
            startup = fn;
        else
            shutdown = fn;
    }
}

void CodeGen::make_tables() {
    auto *ptr = llvm::PointerType::getUnqual(ctx);
    for (uint32_t n = 0; n < types.size(); ++n) {
        TypeId id{n};
        auto &t = types[id];
        if (!t.dynamic || !t.complete)
            continue;
        std::vector<Constant *> slots;
        for (auto member : t.slots)
            slots.push_back(member ? function(member) : destructors.at(id));
        if (slots.empty())
            slots.push_back(llvm::ConstantPointerNull::get(ptr));
        auto *array = llvm::ArrayType::get(ptr, slots.size());
        auto *table = new GlobalVariable(module, array, true, Linkage::InternalLinkage,
                                         llvm::ConstantArray::get(array, slots),
                                         "__huc.table." + p.symbols[t.declaration].qualified);
        table->setAlignment(llvm::Align(8));
        tables[id] = table;
    }
}
void CodeGen::entry_point() {
    if (!p.entry)
        return;
    auto *type = llvm::FunctionType::get(llvm::Type::getInt32Ty(ctx), false);
    auto *fn = Function::Create(type, Linkage::ExternalLinkage, "main", module);
    bridge.defaults(*fn);
    llvm::IRBuilder<> ir(llvm::BasicBlock::Create(ctx, "entry", fn));
    if (debug)
        ir.SetCurrentDebugLocation(debug->entry(fn));
    if (startup)
        ir.CreateCall(startup);
    auto *result = ir.CreateCall(function(p.entry));
    require_inline(result, p.entry, p.symbols[p.entry].span);
    if (shutdown)
        ir.CreateCall(shutdown);
    ir.CreateRet(result);
    for (auto &op : fn->getEntryBlock())
        mark(&op, p.symbols[p.entry].span);
}
void CodeGen::emit(const mir::Body &body) {
    if (body.symbol) {
        Emitter(*this, body, function(body.symbol), signatures.at(body.symbol)).run();
        return;
    }
    Function *fn;
    Signature sig;
    sig.result.kind = Pass::Ignore;
    if (body.destroyed) {
        fn = destructors.at(body.destroyed);
        sig.arguments.push_back({Pass::Direct, llvm::PointerType::getUnqual(ctx)});
    } else
        fn = body.role == Role::Startup ? startup : shutdown;
    Emitter(*this, body, fn, std::move(sig)).run();
}
void CodeGen::require_inline(llvm::CallInst *call, SymbolId id, Span site) {
    if (!p.symbols[id].attrs.inline_)
        return;
    auto *index = llvm::ConstantInt::get(llvm::Type::getInt64Ty(ctx), required_inlines.size());
    required_inlines.emplace_back(id, site);
    call->setMetadata("huc.required.inline",
                      llvm::MDNode::get(ctx, llvm::ConstantAsMetadata::get(index)));
}

// A call through a stored address is permitted even if the optimizer later
// determines its target. Check only obligations placed on direct HUC calls.
void CodeGen::verify_inlining() {
    if (required_inlines.empty())
        return;
    for (auto &fn : module)
        for (auto &block : fn)
            for (auto &inst : block) {
                auto *tag = inst.getMetadata("huc.required.inline");
                if (!tag)
                    continue;
                auto i =
                    llvm::mdconst::extract<llvm::ConstantInt>(tag->getOperand(0))->getZExtValue();
                auto [id, site] = required_inlines.at(i);
                auto &sym = p.symbols[id];
                d.report(D::err_inline_required, site, {sym.name})
                    .note(D::note_declaration, sym.span, {sym.name});
                return;
            }
}
Output CodeGen::run(const mir::Unit &unit) {
    if (d.failed())
        return {};
    declare(unit);
    if (d.failed())
        return {};
    if (options.debug)
        debug = std::make_unique<DebugInfo>(*this);
    make_tables();
    make_globals();
    for (auto &body : unit.bodies)
        emit(body);
    entry_point();
    if (debug)
        debug->finish();
    if (d.failed() || !bridge.link(module) || !target.optimize(module))
        return {};
    verify_inlining();
    if (d.failed())
        return {};
    Output output;
    write_ir(output);
    if (options.bitcode) {
        llvm::raw_string_ostream bytes(output.bitcode);
        llvm::WriteBitcodeToFile(module, bytes);
    }
    if (options.object)
        output.object = target.object(module);
    return d.failed() ? Output{} : std::move(output);
}
Output generate(Program &p, const mir::Unit &unit, foreign::Session &c, const Sources &s,
                Diagnostics &d, Options opts) {
    return CodeGen(p, c, s, d, std::move(opts)).run(unit);
}
} // namespace huc::backend

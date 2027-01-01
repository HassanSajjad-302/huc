#include "huc0/CodeGen.h"
#include "llvm/IR/Attributes.h"
#include <algorithm>

namespace huc::backend {
using front::Convention;
namespace {
void unsupported(Passing p, Diagnostics &d, Span span) {
    if (p.kind == Pass::Unsupported)
        d.report(D::err_unsupported, span, {"C ABI classification", "x86-64 Linux"});
}
} // namespace
llvm::Type *CodeGen::scalar(TypeId id) const {
    auto &t = types[id];
    if (t.kind == Kind::Void || t.kind == Kind::Never)
        return llvm::Type::getVoidTy(ctx);
    if (t.kind == Kind::Bool)
        return llvm::Type::getInt1Ty(ctx);
    if (t.kind == Kind::Float)
        return t.size == 4 ? llvm::Type::getFloatTy(ctx) : llvm::Type::getDoubleTy(ctx);
    if (t.pointer() || t.kind == Kind::Null || (t.callable() && !t.slot()))
        return llvm::PointerType::getUnqual(ctx);
    if (t.kind == Kind::Integer || t.kind == Kind::Enum || t.slot())
        return llvm::IntegerType::get(ctx, t.size * 8);
    throw CompilerError("LLVM types", "expected scalar type, got " + t.name);
}
llvm::Type *CodeGen::memory(TypeId id) const {
    auto &t = types[id];
    if (t.kind == Kind::Bool)
        return llvm::Type::getInt8Ty(ctx);
    if (t.aggregate())
        return llvm::ArrayType::get(llvm::Type::getInt8Ty(ctx), t.size);
    return scalar(id);
}

foreign::TypeId CodeGen::representation(TypeId id) {
    auto &t = types[id];
    using K = foreign::Kind;
    if (t.kind == Kind::Array) {
        if (!t.representation)
            t.representation = c.array(representation(t.element), t.count);
        // C adjusts bare array arguments to pointers. Ask about a plain
        // record with the array as its single inline field instead.
        foreign::MemberLayout part{t.representation};
        return c.record({&part, 1}, 0, 0);
    }
    if (t.representation)
        return t.representation;
    if (t.kind == Kind::Bool)
        return c.scalar(K::Bool, 1);
    if (t.kind == Kind::Void || t.kind == Kind::Never)
        return c.scalar(K::Void, 0);
    if (t.pointer() || (t.callable() && !t.slot()))
        return c.scalar(K::Pointer, 8);
    if (t.kind == Kind::Float)
        return c.scalar(K::Float, t.size);
    if (t.kind == Kind::Integer || t.kind == Kind::Enum || t.slot())
        return c.scalar(t.is_signed ? K::Signed : K::Unsigned, t.size);
    throw CompilerError("ABI", "no representation for " + t.name);
}

Signature CodeGen::classify(TypeId sig_id, SymbolId sym, std::span<const TypeId> extra) {
    auto &sig = types[sig_id].signature;
    auto span = sym ? p.symbols[sym].span : Span{};
    Signature desc;
    desc.parameters = sig.parameters;
    if (fieldwise_init(sym))
        desc.parameters.resize(1);
    size_t fixed = desc.parameters.size();
    desc.parameters.insert(desc.parameters.end(), extra.begin(), extra.end());
    desc.return_type = sig.result;
    auto *pointer = llvm::PointerType::getUnqual(ctx);
    if (sig.calling == Convention::C) {
        auto signature = sym && p.symbols[sym].foreign ? c.decl(p.symbols[sym].foreign).type
                                                       : types[sig_id].foreign;
        if (!signature) {
            std::vector<foreign::TypeId> params;
            for (auto param : sig.parameters)
                params.push_back(representation(param));
            signature = c.function(representation(sig.result), params, sig.variadic);
        }
        std::vector<foreign::TypeId> varargs;
        for (auto param : extra)
            varargs.push_back(representation(param));
        auto classified = bridge.classify(signature, varargs);
        desc.result = classified.result;
        desc.arguments = std::move(classified.args);
    } else {
        auto native = [&](TypeId t) {
            if (t == front::void_type || t == front::never_type)
                return Passing{Pass::Ignore};
            auto &type = types[t];
            if (!type.aggregate())
                return Passing{Pass::Direct, scalar(t)};
            if (type.relocatable) {
                // A fieldless native structure still has addressable storage.
                // Its padding carries no value across a call. A base or a
                // virtual table pointer can carry data even without fields.
                if (type.kind == Kind::Record && !type.foreign && !type.base && !type.dynamic &&
                    type.fields.empty())
                    return Passing{Pass::Ignore};
                auto info = bridge.classify(c.function(representation(t), {})).result;
                if (info.kind == Pass::Direct || info.kind == Pass::Ignore)
                    return info;
            }
            return Passing{Pass::Indirect, nullptr, 0, type.align};
        };
        desc.result = native(sig.result);
        for (auto param : desc.parameters)
            desc.arguments.push_back(native(param));
    }
    if (desc.arguments.size() != desc.parameters.size()) {
        d.report(D::err_unsupported, span, {"signature " + types[sig_id].name, "target ABI"});
        return desc;
    }
    unsupported(desc.result, d, span);
    for (auto arg : desc.arguments)
        unsupported(arg, d, span);
    if (d.failed())
        return desc;

    auto &attrs = desc.attrs;
    auto attr = [&](unsigned index, llvm::Attribute::AttrKind kind) {
        attrs = attrs.addAttributeAtIndex(ctx, index, kind);
    };
    auto aggregate = [&](TypeId id) {
        if (types[id].foreign && types[id].aggregate())
            return bridge.storage(types[id].foreign);
        return memory(id);
    };
    std::vector<llvm::Type *> arguments;
    auto &ret = desc.result;
    auto *result = ret.coerce ? ret.coerce : llvm::Type::getVoidTy(ctx);
    if (ret.kind == Pass::Indirect) {
        arguments.push_back(pointer);
        const auto &type = types[sig.result];
        llvm::AttrBuilder out(ctx);
        out.addAlignmentAttr(llvm::Align(ret.alignment));
        if (type.relocatable)
            out.addAttribute(llvm::Attribute::NoAlias);

        // Native callees write through an ordinary first argument and
        // return void. On x86-64, sret would also require returning the
        // address in RAX and prevent a tail jump to a void helper.
        if (sig.calling == Convention::C) {
            out.addStructRetAttr(aggregate(sig.result));
        } else if (type.relocatable && type.size) {
            // The caller reserves the entire result slot before entry.
            // Even a same-value store is safe then (HUC0 sections 6.2
            // and 6.7). Helpers may still capture a derived pointer.
            out.addAttribute(llvm::Attribute::NonNull);
            out.addDereferenceableAttr(type.size);
            out.addAttribute(llvm::Attribute::Writable);
            // No defined execution unwinds through a HUC frame.
            out.addAttribute(llvm::Attribute::DeadOnUnwind);
        }
        attrs = attrs.addParamAttributes(ctx, 0, out);
    }
    if (ret.kind == Pass::Extend)
        attr(0, ret.sign ? llvm::Attribute::SExt : llvm::Attribute::ZExt);
    for (size_t i = 0; i < fixed; ++i) {
        auto &pass = desc.arguments[i];
        auto param = desc.parameters[i];
        auto index = arguments.size();
        if (pass.kind == Pass::Ignore)
            continue;
        if (pass.kind == Pass::Indirect) {
            arguments.push_back(pointer);
            llvm::AttrBuilder in(ctx);
            in.addAlignmentAttr(llvm::Align(pass.alignment));
            if (pass.byval)
                in.addByValAttr(aggregate(param));
            // The caller provides the entire native parameter slot at entry,
            // even when some bytes are unwritten. These facts cover only
            // the slot. A non-relocatable value can retain earlier aliases.
            const auto &type = types[param];
            if (sig.calling != Convention::C && type.relocatable) {
                in.addAttribute(llvm::Attribute::NoAlias);
                if (type.size)
                    in.addDereferenceableAttr(type.size);
            }
            attrs = attrs.addParamAttributes(ctx, index, in);
        } else if (pass.flatten && llvm::isa<llvm::StructType>(pass.coerce)) {
            auto fields = llvm::cast<llvm::StructType>(pass.coerce)->elements();
            arguments.insert(arguments.end(), fields.begin(), fields.end());
        } else {
            arguments.push_back(pass.coerce);
            if (pass.kind == Pass::Extend)
                attr(index + 1, pass.sign ? llvm::Attribute::SExt : llvm::Attribute::ZExt);
        }
        if (sym && i < p.symbols[sym].params.size() &&
            p.symbols[p.symbols[sym].params[i]].attrs.noalias)
            attr(index + 1, llvm::Attribute::NoAlias);
    }
    desc.ir = llvm::FunctionType::get(result, arguments, sig.variadic);
    return desc;
}

// Pack and unpack through memory, including the target's direct offset.
// No typed read is performed on padding or unwritten scalar subobjects.
Value *Emitter::unpack(PlaceId id, const Passing &pass) {
    if (!info(type(id)).aggregate() && pass.coerce == cg.scalar(type(id)))
        return load(id);
    auto *base = ptr(id);
    auto size = cg.module.getDataLayout().getTypeStoreSize(pass.coerce).getFixedValue();
    auto available = info(type(id)).size - pass.offset;
    if (pass.offset)
        base = ir.CreateConstGEP1_64(ir.getInt8Ty(), base, pass.offset);
    if (size > available) {
        auto *aligned = allocate(pass.coerce, 1, "abi.scratch");
        ir.CreateMemCpy(aligned, llvm::Align(1), base, llvm::Align(1), available);
        base = aligned;
    }
    return ir.CreateAlignedLoad(pass.coerce, base, llvm::Align(1));
}
void Emitter::pack(PlaceId id, const Passing &pass, Value *v) {
    if (!info(type(id)).aggregate() && v->getType() == cg.scalar(type(id))) {
        store(id, v);
        return;
    }
    auto *base = ptr(id);
    auto size = cg.module.getDataLayout().getTypeStoreSize(pass.coerce).getFixedValue();
    auto available = info(type(id)).size - pass.offset;
    if (pass.offset)
        base = ir.CreateConstGEP1_64(ir.getInt8Ty(), base, pass.offset);
    if (size > available) {
        auto *aligned = allocate(pass.coerce, 1, "abi.scratch");
        ir.CreateAlignedStore(v, aligned, llvm::Align(1));
        ir.CreateMemCpy(base, llvm::Align(1), aligned, llvm::Align(1), available);
    } else
        ir.CreateAlignedStore(v, base, llvm::Align(1));
}

void Emitter::bind_arguments() {
    unsigned arg = abi.result.kind == Pass::Indirect ? 1 : 0;
    for (size_t j = 0; j < body.params.size(); ++j) {
        auto slot = body.params[j];
        auto &pass = abi.arguments[j];
        if (pass.kind == Pass::Ignore)
            continue;
        if (pass.kind == Pass::Indirect || body.places[slot].storage == mir::Storage::Receiver) {
            locations[slot.index].operand = fn->getArg(arg++);
        } else if (pass.flatten && llvm::isa<llvm::StructType>(pass.coerce)) {
            Value *v = llvm::PoisonValue::get(pass.coerce);
            for (unsigned i = 0; i < pass.coerce->getStructNumElements(); ++i)
                v = ir.CreateInsertValue(v, fn->getArg(arg++), {i});
            pack(slot, pass, v);
        } else
            pack(slot, pass, fn->getArg(arg++));
    }
}

Value *Emitter::virtual_method(Value *receiver, Value *off) {
    auto *table = ir.CreateLoad(ir.getPtrTy(), receiver);
    auto *entry = ir.CreateGEP(ir.getInt8Ty(), table, off);
    return ir.CreateLoad(ir.getPtrTy(), entry);
}

void Emitter::call(const Instruction &op) {
    // The caller has already bound the arguments to their fields. Keep
    // the call in MIR for diagnostics, but avoid exposing the receiver's
    // address to an empty function before scalar replacement.
    const bool direct = op.symbol && op.slot < 0;
    if (direct && cg.empty_fieldwise_inits.contains(op.symbol))
        return;

    auto &sig = cg.types[op.signature].signature;
    auto extra = sig.variadic ? op.args.size() - sig.parameters.size() : 0;
    std::vector<TypeId> extra_types;
    for (size_t i = op.args.size() - extra; i < op.args.size(); ++i)
        extra_types.push_back(type(op.args[i]));
    auto layout = op.symbol && !extra ? cg.signatures.at(op.symbol)
                                      : cg.classify(op.signature, op.symbol, extra_types);
    if (!layout.ir)
        throw CompilerError("ABI", "unclassified call", op.span);
    Value *target;
    if (op.slot >= 0)
        target = virtual_method(load(op.args.front()), ir.getInt64(op.slot * 8ULL));
    else if (op.symbol)
        target = cg.function(op.symbol);
    else if (info(op.signature).slot()) {
        auto *index = ir.CreateSub(ir.CreateZExt(load(op.left), ir.getInt64Ty()), ir.getInt64(1));
        target = virtual_method(load(op.args.front()), index);
    } else
        target = load(op.left);
    std::vector<Value *> args;
    if (layout.result.kind == Pass::Indirect)
        args.push_back(ptr(op.dest));
    for (size_t i = 0; i < op.args.size(); ++i) {
        auto &part = layout.arguments.at(i);
        auto source = op.args[i];
        if (part.kind == Pass::Ignore)
            continue;
        if (part.kind == Pass::Indirect) {
            args.push_back(ptr(source));
            continue;
        }
        auto *v = unpack(source, part);
        if (part.flatten && llvm::isa<llvm::StructType>(v->getType())) {
            for (unsigned i = 0; i < v->getType()->getStructNumElements(); ++i)
                args.push_back(ir.CreateExtractValue(v, {i}));
        } else
            args.push_back(v);
    }
    auto *call = ir.CreateCall(layout.ir, target, args);
    call->setAttributes(layout.attrs);
    if (direct)
        cg.require_inline(call, op.symbol, op.span);
    if (sig.result == front::never_type)
        call->setDoesNotReturn();
    if (layout.result.kind == Pass::Direct || layout.result.kind == Pass::Extend)
        pack(op.dest, layout.result, call);
}
} // namespace huc::backend

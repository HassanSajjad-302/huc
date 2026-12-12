#include "huc0/CodeGen.h"

namespace huc::backend {

Constant *CodeGen::number(TypeId type, uint64_t bits) const {
    auto *out = scalar(type);
    if (out->isPointerTy())
        return llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(out));
    if (out->isFloatingPointTy()) {
        auto &semantics =
            out->isFloatTy() ? llvm::APFloat::IEEEsingle() : llvm::APFloat::IEEEdouble();
        return llvm::ConstantFP::get(
            ctx, llvm::APFloat(semantics, llvm::APInt(types[type].size * 8, bits)));
    }
    // The HIR carries a sign-extended 64-bit pattern. LLVM 23 requires
    // explicit truncation to canonicalize unused high bits.
    return llvm::ConstantInt::get(out, bits, false, true);
}

Value *Emitter::truth(Value *v) {
    if (v->getType()->isIntegerTy(1))
        return v;
    return ir.CreateIsNotNull(v);
}
Value *Emitter::convert(Value *v, TypeId from, TypeId to) {
    auto *dest = cg.scalar(to);
    auto *source = v->getType();
    if (dest == source)
        return v;
    if (dest->isIntegerTy(1))
        return truth(v);
    if (source->isPointerTy() && dest->isIntegerTy())
        return ir.CreatePtrToInt(v, dest);
    if (dest->isPointerTy() && source->isIntegerTy())
        return ir.CreateIntToPtr(v, dest);
    if (dest->isFloatingPointTy()) {
        if (source->isFloatingPointTy())
            return ir.CreateFPCast(v, dest);
        return info(from).is_signed ? ir.CreateSIToFP(v, dest) : ir.CreateUIToFP(v, dest);
    }
    if (source->isFloatingPointTy())
        return info(to).is_signed ? ir.CreateFPToSI(v, dest) : ir.CreateFPToUI(v, dest);
    return ir.CreateIntCast(v, dest, info(from).is_signed);
}

namespace {
using llvm::CmpInst;
CmpInst::Predicate predicate(std::string_view op, bool fp, bool sign) {
    if (fp) {
        if (op == "==")
            return CmpInst::FCMP_OEQ;
        if (op == "!=")
            return CmpInst::FCMP_UNE;
        if (op == "<")
            return CmpInst::FCMP_OLT;
        if (op == "<=")
            return CmpInst::FCMP_OLE;
        if (op == ">")
            return CmpInst::FCMP_OGT;
        return CmpInst::FCMP_OGE;
    }
    if (op == "==")
        return CmpInst::ICMP_EQ;
    if (op == "!=")
        return CmpInst::ICMP_NE;
    if (op == "<")
        return sign ? CmpInst::ICMP_SLT : CmpInst::ICMP_ULT;
    if (op == "<=")
        return sign ? CmpInst::ICMP_SLE : CmpInst::ICMP_ULE;
    if (op == ">")
        return sign ? CmpInst::ICMP_SGT : CmpInst::ICMP_UGT;
    return sign ? CmpInst::ICMP_SGE : CmpInst::ICMP_UGE;
}
Value *calculate(CodeGen &cg, llvm::IRBuilderBase &ir, std::string_view op, Value *left, TypeId lhs,
                 Value *right, TypeId rhs, TypeId result) {
    auto &a = cg.types[lhs];
    auto &b = cg.types[rhs];
    const bool fp = a.kind == Kind::Float;
    if (op == "==" || op == "!=" || op == "<" || op == ">" || op == "<=" || op == ">=") {
        bool sign = a.is_signed;
        // For mixed signedness a single extra bit always suffices, even
        // for an i64 compared to a u64 with its high bit set.
        if (a.kind == Kind::Integer && b.kind == Kind::Integer && lhs != rhs) {
            auto width = std::max(a.size, b.size) * 8 + (a.is_signed != b.is_signed);
            auto *common = ir.getIntNTy(width);
            left = ir.CreateIntCast(left, common, a.is_signed);
            right = ir.CreateIntCast(right, common, b.is_signed);
            sign = a.is_signed || b.is_signed;
        }
        auto cmp = predicate(op, fp, sign);
        return fp ? ir.CreateFCmp(cmp, left, right) : ir.CreateICmp(cmp, left, right);
    }
    if (op == "&&" || op == "||") {
        auto *x = ir.CreateIsNotNull(left);
        auto *y = ir.CreateIsNotNull(right);
        return op == "&&" ? ir.CreateAnd(x, y) : ir.CreateOr(x, y);
    }
    if (a.pointer() || b.pointer()) {
        if (a.pointer() && b.pointer()) {
            auto *diff = ir.CreateSub(ir.CreatePtrToInt(left, ir.getInt64Ty()),
                                      ir.CreatePtrToInt(right, ir.getInt64Ty()));
            return ir.CreateSDiv(diff, ir.getInt64(cg.types[a.element].size));
        }
        auto *n = ir.CreateIntCast(a.pointer() ? right : left, ir.getInt64Ty(),
                                   a.pointer() ? b.is_signed : a.is_signed);
        if (op == "-")
            n = ir.CreateNeg(n);
        return ir.CreateGEP(cg.memory(a.pointer() ? a.element : b.element),
                            a.pointer() ? left : right, n);
    }
    if (fp) {
        if (op == "+")
            return ir.CreateFAdd(left, right);
        if (op == "-")
            return ir.CreateFSub(left, right);
        if (op == "*")
            return ir.CreateFMul(left, right);
        if (op == "/")
            return ir.CreateFDiv(left, right);
    }
    bool sign = cg.types[result].is_signed;
    if (op == "+")
        return ir.CreateAdd(left, right, "", false, sign);
    if (op == "-")
        return ir.CreateSub(left, right, "", false, sign);
    if (op == "*")
        return ir.CreateMul(left, right, "", false, sign);
    if (op == "/")
        return sign ? ir.CreateSDiv(left, right) : ir.CreateUDiv(left, right);
    if (op == "%")
        return sign ? ir.CreateSRem(left, right) : ir.CreateURem(left, right);
    if (op == "|")
        return ir.CreateOr(left, right);
    if (op == "&")
        return ir.CreateAnd(left, right);
    if (op == "^")
        return ir.CreateXor(left, right);
    if (op == "<<" || op == ">>") {
        right = ir.CreateIntCast(right, left->getType(), false);
        if (op == "<<")
            return ir.CreateShl(left, right);
        return sign ? ir.CreateAShr(left, right) : ir.CreateLShr(left, right);
    }
    throw CompilerError("operators", "unexpected binary operator " + std::string(op));
}
} // namespace
Value *Emitter::binary(std::string_view op, Value *l, TypeId a, Value *r, TypeId b, TypeId type) {
    return calculate(cg, ir, op, l, a, r, b, type);
}
Constant *CodeGen::operation(std::string_view op, TypeId result, Constant *l, TypeId a, Constant *r,
                             TypeId b) {
    llvm::IRBuilder<> ir(ctx);
    if (auto *value = llvm::dyn_cast<Constant>(calculate(*this, ir, op, l, a, r, b, result)))
        return value;
    throw CompilerError("global initializer", "constant operation did not fold");
}
} // namespace huc::backend

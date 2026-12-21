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
} // namespace

Value *Emitter::element_address(TypeId element, Value *base, Value *index, TypeId index_type,
                                bool subtract) {
    // Widen before negating. Subtracting an i8 index of -128 advances by 128.
    auto *n = ir.CreateIntCast(index, ir.getInt64Ty(), info(index_type).is_signed);
    if (subtract)
        n = ir.CreateNeg(n);
    // Both indexing and pointer offsets stay in the same storage region,
    // including its permitted end. A step can go backwards.
    return ir.CreateInBoundsGEP(cg.memory(element), base, n);
}

Value *Emitter::binary(std::string_view op, Value *left, TypeId lhs, Value *right, TypeId rhs,
                       TypeId result) {
    auto &a = cg.types[lhs];
    auto &b = cg.types[rhs];
    const bool fp = a.kind == Kind::Float;
    if (op == "==" || op == "!=" || op == "<" || op == ">" || op == "<=" || op == ">=") {
        bool sign = a.is_signed;
        if (a.kind == Kind::Integer && b.kind == Kind::Integer && lhs != rhs) {
            const bool mixed = a.is_signed != b.is_signed;
            const bool full_unsigned = mixed && (a.is_signed ? b.size : a.size) == 8;
            const bool ordered = op != "==" && op != "!=";
            auto width = std::max(a.size, b.size) * 8;
            // An extra bit represents both ranges. Avoid i65 for ordering:
            // it breaks packed comparisons. A narrower unsigned operand
            // already fits in i64. A u64 with bit 63 set exceeds every i64.
            if ((mixed && width < 64) || (full_unsigned && !ordered))
                ++width;
            auto *common = ir.getIntNTy(width);
            left = ir.CreateIntCast(left, common, a.is_signed);
            right = ir.CreateIntCast(right, common, b.is_signed);
            sign = a.is_signed || b.is_signed;
            if (full_unsigned && ordered) {
                auto *u = a.is_signed ? right : left;
                auto *zero = llvm::ConstantInt::get(common, 0);
                auto *cmp = ir.CreateICmp(predicate(op, false, true), left, right);
                bool above = a.is_signed ? op == "<" || op == "<=" : op == ">" || op == ">=";
                return above ? ir.CreateOr(ir.CreateICmpSLT(u, zero), cmp)
                             : ir.CreateAnd(ir.CreateICmpSGE(u, zero), cmp);
            }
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
        if (a.pointer())
            return element_address(a.element, left, right, rhs, op == "-");
        return element_address(b.element, right, left, lhs);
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
} // namespace huc::backend

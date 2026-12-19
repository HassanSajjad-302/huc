#include "clang/AST/ASTContext.h"
#include "clang/AST/Attr.h"
#include "clang/AST/Expr.h"
#include "clang/Internal.h"

namespace huc::foreign {
using namespace clang;
namespace {
Expr *literal(ASTContext &ctx, unsigned value) {
    // Clang stores an evaluated ConstantExpr on bit-fields. The layout
    // builder reads that APValue without running Sema again.
    auto *number = IntegerLiteral::Create(ctx, llvm::APInt(32, value), ctx.UnsignedIntTy, {});
    return ConstantExpr::Create(ctx, number, APValue(llvm::APSInt(llvm::APInt(32, value), true)));
}
void alignment(ASTContext &ctx, clang::Decl *decl, unsigned align) {
    if (align)
        decl->addAttr(AlignedAttr::CreateImplicit(ctx, true, literal(ctx, align)));
}
} // namespace

bool Session::char_is_signed() const {
    return impl_->units.front()->ci->getASTContext().CharTy->isSignedIntegerType();
}

TypeId Session::scalar(Kind kind, unsigned size) {
    auto &unit = *impl_->units.front();
    auto &ctx = unit.ci->getASTContext();
    QualType t;
    switch (kind) {
    case Kind::Void:
        t = ctx.VoidTy;
        break;
    case Kind::Bool:
        t = ctx.BoolTy;
        break;
    case Kind::Char:
        t = ctx.CharTy;
        break;
    case Kind::Signed:
    case Kind::Unsigned:
        t = ctx.getIntTypeForBitwidth(size * 8, kind == Kind::Signed);
        break;
    case Kind::Float:
        t = size == 4 ? ctx.FloatTy : ctx.DoubleTy;
        break;
    case Kind::Pointer:
        t = ctx.VoidPtrTy;
        break;
    default:
        throw CompilerError("layout", "expected scalar representation");
    }
    return impl_->convert(unit, t);
}

// Generate a record description in the AST, without compiling any synthetic
// C source. Clang owns the target's bit allocation and ABI classification.
TypeId Session::record(std::span<const MemberLayout> fields, unsigned pack, unsigned align,
                       bool is_union) {
    auto &unit = *impl_->units.front();
    auto &ctx = unit.ci->getASTContext();
    auto *decl = RecordDecl::Create(ctx, is_union ? TagTypeKind::Union : TagTypeKind::Struct,
                                    ctx.getTranslationUnitDecl(), {}, {}, nullptr);
    decl->startDefinition();
    if (pack)
        decl->addAttr(MaxFieldAlignmentAttr::CreateImplicit(ctx, pack * 8));
    alignment(ctx, decl, align);
    unsigned index = 0;
    for (auto &field : fields) {
        auto q = impl_->raw_types.at(field.type.index).type;
        auto *name = field.unnamed ? nullptr : &ctx.Idents.get("member" + std::to_string(index++));
        auto *bits = field.width ? literal(ctx, *field.width) : nullptr;
        auto *member =
            FieldDecl::Create(ctx, decl, {}, {}, name, q, nullptr, bits, false, ICIS_NoInit);
        alignment(ctx, member, field.align);
        decl->addDecl(member);
    }
    decl->completeDefinition();
    return impl_->convert(unit, ctx.getCanonicalTagType(decl));
}

TypeId Session::array(TypeId type, uint64_t count) {
    auto &unit = *impl_->units.front();
    auto &ctx = unit.ci->getASTContext();
    auto q = impl_->raw_types.at(type.index).type;
    return impl_->convert(unit, ctx.getConstantArrayType(q, llvm::APInt(64, count), nullptr,
                                                         ArraySizeModifier::Normal, 0));
}

TypeId Session::function(TypeId result, std::span<const TypeId> args, bool variadic) {
    auto &unit = *impl_->units.front();
    auto &ctx = unit.ci->getASTContext();
    llvm::SmallVector<QualType, 8> parameters;
    for (auto id : args)
        parameters.push_back(impl_->raw_types.at(id.index).type);
    FunctionProtoType::ExtProtoInfo info;
    info.Variadic = variadic;
    return impl_->convert(
        unit, ctx.getFunctionType(impl_->raw_types.at(result.index).type, parameters, info));
}
} // namespace huc::foreign

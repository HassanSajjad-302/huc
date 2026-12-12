#include "huc0/CodeGen.h"
#include "llvm/IR/Constants.h"
#include <map>

namespace huc::backend {
using front::Op;
using syntax::ExprId;

Constant *CodeGen::string(std::string_view data) {
    auto [it, added] = strings.try_emplace(std::string(data));
    if (added) {
        auto *value = llvm::ConstantDataArray::getString(ctx, data);
        auto *storage = new llvm::GlobalVariable(module, value->getType(), true,
                                                 llvm::GlobalValue::PrivateLinkage, value, ".str");
        storage->setUnnamedAddr(llvm::GlobalValue::UnnamedAddr::Global);
        storage->setAlignment(llvm::Align(1));
        it->second = storage;
    }
    return it->second;
}

namespace {
Constant *stored(Constant *value) {
    if (value->getType()->isIntegerTy(1))
        return llvm::cast<Constant>(
            llvm::IRBuilder<>(value->getContext())
                .CreateZExt(value, llvm::Type::getInt8Ty(value->getContext())));
    return value;
}
Constant *bytes(llvm::LLVMContext &ctx, uint64_t count) {
    return llvm::UndefValue::get(llvm::ArrayType::get(llvm::Type::getInt8Ty(ctx), count));
}
} // namespace

Constant *CodeGen::record_initializer(TypeId type, SymbolId init, const syntax::Expr *expr) {
    auto &t = types[type];
    auto &f = p.symbols[init];
    std::map<uint64_t, Constant *> components;
    std::map<uint64_t, uint8_t> bits;
    if (t.base)
        components[0] = initializer(t.base, {});
    if (t.dynamic) {
        if (t.base) {
            // The first component of a virtual base is the same table slot.
            auto *base = components.at(0);
            llvm::SmallVector<unsigned> path;
            auto *part = base->getType();
            while (part->isStructTy()) {
                path.push_back(0);
                part = part->getStructElementType(0);
            }
            std::function<Constant *(Constant *, size_t)> replace =
                [&](Constant *c, size_t depth) -> Constant * {
                if (depth == path.size())
                    return tables.at(type);
                auto *record = llvm::cast<llvm::StructType>(c->getType());
                std::vector<Constant *> values;
                for (unsigned i = 0; i < record->getNumElements(); ++i) {
                    auto *item = c->getAggregateElement(i);
                    values.push_back(i ? item : replace(item, depth + 1));
                }
                return llvm::ConstantStruct::get(record, values);
            };
            components[0] = replace(base, 0);
        } else
            components[0] = tables.at(type);
    }
    size_t arg = 1;
    for (auto entry : f.initializers) {
        if (!entry.field)
            continue;
        auto &s = p.symbols[entry.field];
        auto input = entry.parameter ? expr->args.at(arg++) : entry.value;
        auto *v = stored(initializer(s.type, input));
        if (s.attrs.bits) {
            auto *number = llvm::cast<llvm::ConstantInt>(v);
            for (unsigned i = 0; i < *s.attrs.bits; ++i) {
                auto index = s.bit_offset + i;
                bits[index / 8] |= uint8_t(((number->getZExtValue() >> i) & 1) << (index % 8));
            }
        } else
            components[s.bit_offset / 8] = v;
    }
    auto *i8 = llvm::Type::getInt8Ty(ctx);
    for (auto [offset, b] : bits)
        components[offset] = llvm::ConstantInt::get(i8, b);
    std::vector<Constant *> members;
    uint64_t end = 0;
    for (auto [offset, v] : components) {
        if (offset > end)
            members.push_back(bytes(ctx, offset - end));
        members.push_back(v);
        end = offset + module.getDataLayout().getTypeAllocSize(v->getType());
    }
    if (end < t.size)
        members.push_back(bytes(ctx, t.size - end));
    return llvm::ConstantStruct::getAnon(ctx, members, true);
}

Constant *CodeGen::initializer(TypeId type, ExprId id) {
    auto &t = types[type];
    if (!id) {
        if (t.kind == Kind::Record && !t.foreign)
            return record_initializer(type, p.default_init(type), nullptr);
        if (t.kind == Kind::Array) {
            auto *value = stored(initializer(t.element, {}));
            if (!value->isNullValue()) {
                auto *array = llvm::ArrayType::get(value->getType(), t.count);
                return llvm::ConstantArray::get(array, std::vector<Constant *>(t.count, value));
            }
        }
        return llvm::Constant::getNullValue(memory(type));
    }
    auto &h = p.expr(id);
    auto &e = p.tree.exprs[id];
    auto arg = [&](size_t i) {
        auto child = e.args.at(i);
        return initializer(p.expr(child).result_type(), child);
    };
    Constant *value = nullptr;
    llvm::IRBuilder<> ir(ctx);
    switch (h.op) {
    case Op::Value:
    case Op::Layout:
        value = number(h.type, h.bits);
        break;
    case Op::String:
        return string(h.bytes);
    case Op::Function:
        return types[h.type].slot() ? number(type, h.bits) : function(h.symbol);
    case Op::Address:
        return global(p.expr(e.args.front()).symbol);
    case Op::Cast: // Checked callbacks, nulls and plain address-preserving casts.
    case Op::Old:
        value = arg(0);
        break;
    case Op::Array: {
        std::vector<Constant *> items;
        for (auto item : e.args)
            items.push_back(stored(initializer(t.element, item)));
        return llvm::ConstantStruct::getAnon(ctx, items, true);
    }
    case Op::Construct:
        return record_initializer(type, h.symbol, &e);
    case Op::Unary: {
        auto *v = arg(0);
        auto &op = e.op.text;
        auto *x = op == "!"               ? ir.CreateIsNull(v)
                  : op == "~"             ? ir.CreateNot(v)
                  : op != "-"             ? v
                  : t.kind == Kind::Float ? ir.CreateFNeg(v)
                                          : ir.CreateNeg(v);
        value = llvm::cast<Constant>(x);
        break;
    }
    case Op::Binary:
        value = operation(e.op.text, h.type, arg(0), p.expr(e.args[0]).result_type(), arg(1),
                          p.expr(e.args[1]).result_type());
        break;
    default:
        throw CompilerError("globals", "invalid constant initializer", e.span);
    }
    if (h.type == type || value->getType() == scalar(type))
        return value;
    if (t.kind == Kind::Float)
        return llvm::cast<Constant>(ir.CreateFPCast(value, scalar(type)));
    return llvm::cast<Constant>(ir.CreateIntCast(value, scalar(type), types[h.type].is_signed));
}
void CodeGen::make_globals() {
    for (auto id : p.globals) {
        auto &s = p.symbols[id];
        auto *value = s.constant && !s.attrs.noinit
                          ? stored(initializer(s.type, p.definition(id).value))
                          : llvm::UndefValue::get(memory(s.type));
        if (module.getDataLayout().getTypeAllocSize(value->getType()) != types[s.type].size)
            throw CompilerError("globals", "constant layout mismatch: " + s.name, s.span);
        auto *g = new llvm::GlobalVariable(module, value->getType(), s.constant && !s.mut,
                                           llvm::GlobalValue::InternalLinkage, value, mangle(id));
        g->setAlignment(llvm::Align(s.alignment));
        globals[id] = g;
    }
}
} // namespace huc::backend

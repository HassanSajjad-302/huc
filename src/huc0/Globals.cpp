#include "huc0/CodeGen.h"
#include "llvm/IR/Constants.h"
#include <map>

namespace huc::backend {
using front::InitialData;

Constant *CodeGen::string(std::string_view data) {
    auto [it, added] = strings.try_emplace(std::string(data));
    if (added) {
        auto *value = llvm::ConstantDataArray::getString(ctx, data);
        auto *storage = new llvm::GlobalVariable(module, value->getType(), true,
                                                 llvm::GlobalValue::PrivateLinkage, value, ".str");
        // Pool equal bytes here. The address can escape or be compared
        // across startup and later calls, so LLVM must not duplicate it.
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

Constant *CodeGen::record_initializer(const InitialData &data) {
    auto type = data.type;
    auto &t = types[type];
    auto &f = p.symbols[data.symbol];
    std::map<uint64_t, Constant *> components;
    std::map<uint64_t, uint8_t> bits;
    if (t.base)
        components[0] = initializer(data.parts.front());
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
    for (size_t i = 0; i < f.initializers.size(); ++i) {
        auto &entry = f.initializers[i];
        if (!entry.field)
            continue;
        auto &s = p.symbols[entry.field];
        auto *v = stored(initializer(data.parts.at(i)));
        if (s.attrs.bits && !data.parts[i].symbolic()) {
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

Constant *CodeGen::initializer(const InitialData &data) {
    auto &t = types[data.type];
    switch (data.kind) {
    case InitialData::Zero:
        return Constant::getNullValue(memory(data.type));
    case InitialData::Unwritten:
        return llvm::UndefValue::get(memory(data.type));
    case InitialData::Scalar:
        if (t.pointer() && data.bits)
            return llvm::ConstantExpr::getIntToPtr(number(front::usize_type, data.bits),
                                                   scalar(data.type));
        return number(data.type, data.bits);
    case InitialData::Symbol:
    case InitialData::String: {
        Constant *base;
        if (data.kind == InitialData::String)
            base = string(data.bytes);
        else if (p.symbols[data.symbol].kind == front::SymbolKind::Function)
            base = function(data.symbol);
        else
            base = global(data.symbol);
        if (data.bits)
            base = llvm::ConstantExpr::getGetElementPtr(llvm::Type::getInt8Ty(ctx), base,
                                                        number(front::usize_type, data.bits));
        if (t.kind == Kind::Integer)
            return llvm::ConstantExpr::getPtrToInt(base, scalar(data.type));
        return base;
    }
    case InitialData::Bytes:
        return llvm::ConstantDataArray::getString(ctx, data.bytes, false);
    case InitialData::Record:
        return record_initializer(data);
    case InitialData::Array: {
        // Individual records can use different fieldwise initializers.
        // The packed components already occupy the complete element stride.
        std::vector<Constant *> values;
        for (auto &element : data.parts)
            values.push_back(stored(initializer(element)));
        return llvm::ConstantStruct::getAnon(ctx, values, true);
    }
    case InitialData::Repeat: {
        auto *element = stored(initializer(data.parts.front()));
        if (llvm::isa<llvm::UndefValue>(element))
            return llvm::UndefValue::get(memory(data.type));
        if (element->isNullValue())
            return Constant::getNullValue(memory(data.type));
        auto *array = llvm::ArrayType::get(element->getType(), t.count);
        return llvm::ConstantArray::get(array, std::vector<Constant *>(t.count, element));
    }
    }
    throw CompilerError("globals", "unexpected constant data");
}

void CodeGen::make_globals() {
    for (auto id : p.globals) {
        auto &s = p.symbols[id];
        // The initializer can contain the address of this very object.
        // Reserve its identity before building any nested relocations.
        auto *g = new llvm::GlobalVariable(module, memory(s.type), s.constant && !s.mut,
                                           llvm::GlobalValue::InternalLinkage, nullptr, mangle(id));
        g->setAlignment(llvm::Align(s.alignment));
        globals[id] = g;
        auto *value = s.constant ? stored(initializer(p.initializers.at(id)))
                                 : llvm::UndefValue::get(memory(s.type));
        if (module.getDataLayout().getTypeAllocSize(value->getType()) != types[s.type].size)
            throw CompilerError("globals", "constant layout mismatch: " + s.name, s.span);
        g->replaceInitializer(value);
    }
}
} // namespace huc::backend

#include "huc0/CodeGen.h"
#include "llvm/IR/MDBuilder.h"
#include <algorithm>

namespace huc::backend {
using mir::Code;
using mir::Role;
using mir::Storage;

Emitter::Emitter(CodeGen &cg, const mir::Body &b, Function *f, Signature sig)
    // Setup instructions belong to the function name. Using its full
    // body here would map every source breakpoint to the prologue.
    : cg(cg), body(b), origin(b.symbol ? cg.p.definition(b.symbol).name.span : b.span),
      // C declarations can still become aliases during linking. Folding
      // comparisons before that point would give them the wrong identity.
      ir(cg.ctx, llvm::NoFolder{}, llvm::IRBuilderCallbackInserter([this](llvm::Instruction *ins) {
             this->cg.mark(ins, origin);
         })),
      fn(f), abi(std::move(sig)), locations(b.places.size()) {
}

// Keep a scalar intermediate in SSA only if a single definition
// precedes every use within one block. This excludes branch results,
// loop counters and a value kept across a short-circuit operand.
void Emitter::select_values() {
    for (uint32_t i = 0; i < locations.size(); ++i) {
        auto &p = slot(PlaceId{i});
        locations[i].direct = (p.storage == Storage::Temporary || p.storage == Storage::Argument) &&
                              !p.tracked && !p.flag && !p.parent && !p.symbol && !p.bit_width &&
                              !p.is_volatile && !info(p.type).aggregate();
    }
    std::vector<const mir::Block *> writer(locations.size());
    for (auto &block : body.blocks) {
        auto read = [&](PlaceId id) {
            if (id && writer[id.index] != &block)
                locations[id.index].direct = false;
        };
        for (auto &op : block.instructions) {
            read(op.left);
            read(op.right);
            for (auto arg : op.args)
                read(arg);
            if (op.left && (op.code == Code::Address || op.code == Code::Field ||
                            (op.code == Code::Index && !op.bits)))
                locations[op.left.index].direct = false;
            if (op.dest) {
                if (writer[op.dest.index])
                    locations[op.dest.index].direct = false;
                writer[op.dest.index] = &block;
            }
        }
        read(block.end.condition);
    }
}

void Emitter::reserve(PlaceId id) {
    auto &place = slot(id);
    auto name = place.symbol ? cg.p.symbols[place.symbol].name : "v" + std::to_string(id.index);
    locations[id.index].operand = allocate(cg.memory(place.type), place.align, name);
}
Value *Emitter::ptr(PlaceId id) {
    if (!id || id.index >= locations.size())
        throw CompilerError("LLVM places", "invalid MIR place", body.span);
    auto &location = locations[id.index];
    // An ABI coercion can still require an address for a scalar. Make
    // the transition to memory once, before that first access.
    if (location.direct) {
        auto *value = location.operand;
        location.direct = false;
        reserve(id);
        if (value)
            store(id, value);
    }
    if (!location.operand)
        throw CompilerError("LLVM places", "unbound MIR place in " + fn->getName().str(),
                            body.span);
    return location.operand;
}
Value *Emitter::allocate(llvm::Type *ty, unsigned align, llvm::Twine name) {
    auto &entry = fn->getEntryBlock();
    llvm::IRBuilder<> b(&entry, entry.begin());
    auto *v = b.CreateAlloca(ty, nullptr, name);
    v->setAlignment(llvm::Align(align));
    cg.mark(v, origin);
    return v;
}
void Emitter::begin() {
    auto *entry = llvm::BasicBlock::Create(cg.ctx, "entry", fn);
    ir.SetInsertPoint(entry);
    for (size_t i = 0; i < body.blocks.size(); ++i)
        blocks.push_back(llvm::BasicBlock::Create(cg.ctx, "bb" + std::to_string(i), fn));
    select_values();
    if (body.result) {
        if (abi.result.kind == Pass::Indirect)
            locations[body.result.index].operand = fn->getArg(0);
        else
            reserve(body.result);
    }
    for (uint32_t i = 0; i < locations.size(); ++i) {
        PlaceId id{i};
        auto &place = slot(id);
        auto &location = locations[i];
        if (place.flag) {
            location.flag = allocate(ir.getInt1Ty(), 1, "active");
            ir.CreateStore(ir.getFalse(), location.flag);
        }
        switch (place.storage) {
        case Storage::Global: {
            auto *global = cg.global(place.symbol);
            if (cg.p.symbols[place.symbol].thread_local_storage)
                location.operand = ir.CreateThreadLocalAddress(global);
            else
                location.operand = global;
            break;
        }
        case Storage::Result:
            location.operand = ptr(body.result);
            break;
        case Storage::Projection:
        case Storage::Receiver:
            break;
        default:
            if (!location.direct)
                reserve(id);
            break;
        }
    }
    bind_arguments();
    // Direct parts have a fixed address relative to the original argument
    // or local. Materialize it once, before any branch that can use it.
    for (auto &[owner, parts] : body.parts)
        for (auto [field, id] : parts) {
            auto offset = field ? cg.p.symbols[field].bit_offset / 8 : 0;
            locations[id.index].operand = ir.CreateConstGEP1_64(ir.getInt8Ty(), ptr(owner), offset);
        }
    if (cg.debug) {
        cg.debug->begin(fn, body);
        unsigned ordinal = 0;
        for (auto param : body.params)
            cg.debug->variable(ptr(param), slot(param), ++ordinal, entry);
    }
    ir.CreateBr(blocks.front());
}

Value *Emitter::load(PlaceId id) {
    if (locations[id.index].direct)
        return locations[id.index].operand;
    auto &s = slot(id);
    auto *ty = cg.scalar(s.type);
    if (s.bit_width) {
        auto width = (s.first_bit + s.bit_width + 7) / 8 * 8;
        auto *bytes = ir.getIntNTy(width);
        Value *bits = ir.CreateAlignedLoad(bytes, ptr(id), llvm::Align(1), s.is_volatile);
        if (s.first_bit)
            bits = ir.CreateLShr(bits, s.first_bit);
        bits = ir.CreateTrunc(bits, ir.getIntNTy(s.bit_width));
        return ir.CreateIntCast(bits, ty, info(s.type).is_signed);
    }
    auto *v = ir.CreateAlignedLoad(cg.memory(s.type), ptr(id), llvm::Align(s.align), s.is_volatile);
    return ty->isIntegerTy(1) ? ir.CreateTrunc(v, ty) : v;
}
void Emitter::store(PlaceId id, Value *v) {
    auto &s = slot(id);
    auto &location = locations[id.index];
    if (location.direct) {
        location.operand = v;
        return;
    }
    if (s.bit_width) {
        unsigned width = (s.first_bit + s.bit_width + 7) / 8 * 8;
        auto *bytes = ir.getIntNTy(width);
        // The first store can share a byte with unwritten fields.
        // A poison old byte must not poison the bits being initialized.
        auto *old =
            ir.CreateFreeze(ir.CreateAlignedLoad(bytes, ptr(id), llvm::Align(1), s.is_volatile));
        auto mask = llvm::APInt::getBitsSet(width, s.first_bit, s.first_bit + s.bit_width);
        v = ir.CreateIntCast(v, bytes, false);
        if (s.first_bit)
            v = ir.CreateShl(v, s.first_bit);
        v = ir.CreateOr(ir.CreateAnd(old, ~mask), ir.CreateAnd(v, mask));
        ir.CreateAlignedStore(v, ptr(id), llvm::Align(1), s.is_volatile);
        return;
    }
    if (v->getType()->isIntegerTy(1))
        v = ir.CreateZExt(v, ir.getInt8Ty());
    ir.CreateAlignedStore(v, ptr(id), llvm::Align(s.align), s.is_volatile);
}
void Emitter::transfer(PlaceId to, PlaceId from, bool move) {
    auto &t = info(type(to));
    if (!t.aggregate()) {
        store(to, load(from));
        return;
    }
    auto ta = llvm::Align(slot(to).align), fa = llvm::Align(slot(from).align);
    bool vol = slot(to).is_volatile || slot(from).is_volatile;
    if (move)
        ir.CreateMemCpy(ptr(to), ta, ptr(from), fa, t.size, vol);
    else
        ir.CreateMemMove(ptr(to), ta, ptr(from), fa, t.size, vol);
}
void Emitter::set_flag(PlaceId place, bool value) {
    if (!place)
        return;
    if (locations[place.index].flag)
        ir.CreateStore(ir.getInt1(value), locations[place.index].flag);
    if (auto parts = body.parts.find(place); parts != body.parts.end())
        for (auto [_, child] : parts->second)
            set_flag(child, value);
}
void Emitter::drop(PlaceId id, int index) {
    if (!info(type(id)).advanced)
        return;
    auto *destroy = cg.destructors.at(type(id));
    Value *target = destroy;
    if (index >= 0)
        target = virtual_method(ptr(id), ir.getInt64(index * 8ULL));
    ir.CreateCall(destroy->getFunctionType(), target, {ptr(id)});
}

void Emitter::instruction(const Instruction &op) {
    auto dst = op.dest, a = op.left, b = op.right;
    switch (op.code) {
    case Code::Live:
    case Code::EndParts:
    case Code::Deactivate:
        set_flag(dst, false);
        break;
    case Code::Activate:
        set_flag(dst, true);
        break;
    case Code::Use:
    case Code::Observe:
    case Code::Select:
    case Code::BeginInit:
    case Code::Dead:
        break;
    case Code::Drop:
        drop(dst, op.slot);
        set_flag(dst, false);
        break;
    case Code::GuardedDrop: {
        auto *destroy = llvm::BasicBlock::Create(cg.ctx, "cleanup", fn);
        auto *resume = llvm::BasicBlock::Create(cg.ctx, "resume", fn);
        Value *active = ir.getTrue();
        for (auto guard : op.guards)
            active =
                ir.CreateAnd(active, ir.CreateLoad(ir.getInt1Ty(), locations[guard.index].flag));
        ir.CreateCondBr(active, destroy, resume);
        ir.SetInsertPoint(destroy);
        drop(dst, op.slot);
        ir.CreateBr(resume);
        ir.SetInsertPoint(resume);
        set_flag(dst, false);
        break;
    }
    case Code::Copy:
    case Code::CommitCopy:
        transfer(dst, a, false);
        break;
    case Code::Relocate:
        transfer(dst, a, true);
        set_flag(a, false);
        break;
    case Code::Zero:
        if (slot(dst).bit_width)
            store(dst, cg.number(type(dst), 0));
        else
            ir.CreateMemSet(ptr(dst), ir.getInt8(0), info(type(dst)).size,
                            llvm::Align(slot(dst).align));
        break;
    case Code::Value:
        store(dst, cg.number(type(dst), op.bits));
        break;
    case Code::String:
        store(dst, cg.string(op.text));
        break;
    case Code::Function:
        if (info(type(dst)).slot())
            store(dst, cg.number(type(dst), op.bits));
        else
            store(dst, cg.function(op.symbol));
        break;
    case Code::Unary: {
        auto *operand = load(a);
        if (op.text == "!")
            operand = ir.CreateNot(truth(operand));
        else if (op.text == "-")
            operand = operand->getType()->isFloatingPointTy()
                          ? ir.CreateFNeg(operand)
                          : ir.CreateNeg(operand, "", info(type(a)).is_signed);
        else if (op.text == "~")
            operand = ir.CreateNot(operand);
        store(dst, operand);
        break;
    }
    case Code::Binary: {
        auto *lhs = load(a);
        auto *rhs = load(b);
        store(dst, binary(op.text, lhs, type(a), rhs, type(b), type(dst)));
        break;
    }
    case Code::BitCast: {
        auto &to = info(type(dst)), &from = info(type(a));
        if (!to.aggregate() && !from.aggregate())
            store(dst, ir.CreateBitCast(load(a), cg.scalar(type(dst))));
        else if (to.aggregate() && from.aggregate())
            transfer(dst, a, false);
        else if (from.aggregate())
            store(dst, ir.CreateAlignedLoad(cg.scalar(type(dst)), ptr(a),
                                            llvm::Align(slot(a).align), slot(a).is_volatile));
        else
            ir.CreateAlignedStore(load(a), ptr(dst), llvm::Align(slot(dst).align),
                                  slot(dst).is_volatile);
        break;
    }
    case Code::Convert:
        store(dst, convert(load(a), type(a), type(dst)));
        break;
    case Code::Address:
        store(dst, ptr(a));
        break;
    case Code::Deref:
        locations[dst.index].operand = load(a);
        break;
    case Code::Field:
        locations[dst.index].operand = ir.CreateConstGEP1_64(ir.getInt8Ty(), ptr(a), op.bits);
        break;
    case Code::Index: {
        auto *base = op.bits ? load(a) : ptr(a);
        locations[dst.index].operand = element_address(type(dst), base, load(b), type(b));
        break;
    }
    case Code::Call:
        call(op);
        break;
    case Code::SetTable:
        ir.CreateStore(cg.tables.at(type(dst)), ptr(dst));
        break;
    case Code::ReadTable:
        store(dst, ir.CreateLoad(ir.getInt64Ty(), ptr(a)));
        break;
    case Code::RestoreTable:
        ir.CreateStore(load(a), ptr(dst));
        break;
    default:
        throw CompilerError("LLVM emission", "MIR still has abstract operations", op.span);
    }
}
void Emitter::terminate(const mir::Terminator &end) {
    using mir::End;
    switch (end.kind) {
    case End::Jump: {
        auto *br = ir.CreateBr(blocks.at(end.yes.index));
        if (end.unroll) {
            auto &ctx = cg.ctx;
            auto *hint =
                llvm::MDNode::get(ctx, {llvm::MDString::get(ctx, "llvm.loop.unroll.count"),
                                        llvm::ConstantAsMetadata::get(ir.getInt32(end.unroll))});
            auto *node = llvm::MDNode::getDistinct(ctx, {nullptr, hint});
            node->replaceOperandWith(0, node);
            br->setMetadata("llvm.loop", node);
        }
        break;
    }
    case End::Branch: {
        llvm::MDNode *weights = nullptr;
        if (end.likely)
            weights = llvm::MDBuilder(cg.ctx).createBranchWeights(end.likely > 0 ? 2000 : 1,
                                                                  end.likely < 0 ? 2000 : 1);
        ir.CreateCondBr(truth(load(end.condition)), blocks.at(end.yes.index),
                        blocks.at(end.no.index), weights);
        break;
    }
    case End::Switch: {
        auto *otherwise = end.yes ? blocks.at(end.yes.index)
                                  : llvm::BasicBlock::Create(cg.ctx, "switch.unreachable", fn);
        if (!end.yes)
            llvm::IRBuilder<>(otherwise).CreateUnreachable();
        auto *value = load(end.condition);
        bool hinted = end.likely != 0;
        size_t largest = 1, cases = 0;
        for (auto &arm : end.arms) {
            cases += arm.values.size();
            largest = std::max(largest, arm.values.size());
            hinted |= arm.likely != 0;
        }
        auto *dispatch = ir.CreateSwitch(value, otherwise, cases);
        // Use the branch hint ratio with an intermediate weight for
        // unmarked arms. Scale together before dividing each arm's total
        // so even a long unlikely list can share the weight evenly.
        auto scale = std::min<size_t>(largest, UINT32_MAX / 2000);
        auto weight = [scale](int hint) -> uint32_t {
            return scale * (hint > 0 ? 2000 : hint < 0 ? 1 : 45);
        };
        llvm::SmallVector<uint32_t> weights;
        if (hinted) {
            weights.reserve(cases + 1);
            weights.push_back(end.yes ? weight(end.likely) : 0u);
        }
        for (auto &arm : end.arms) {
            auto total = weight(arm.likely);
            auto count = arm.values.size();
            for (size_t j = 0; j < count; ++j) {
                auto *key =
                    llvm::cast<llvm::ConstantInt>(cg.number(type(end.condition), arm.values[j]));
                dispatch->addCase(key, blocks.at(arm.target.index));
                if (hinted)
                    weights.push_back(total / count + (j < total % count));
            }
        }
        if (hinted)
            dispatch->setMetadata(llvm::LLVMContext::MD_prof,
                                  llvm::MDBuilder(cg.ctx).createBranchWeights(weights));
        break;
    }
    case End::Return:
        if (abi.result.kind == Pass::Ignore || abi.result.kind == Pass::Indirect)
            ir.CreateRetVoid();
        else
            ir.CreateRet(unpack(body.result, abi.result));
        break;
    case End::Unreachable:
        ir.CreateUnreachable();
        break;
    default:
        throw CompilerError("LLVM emission", "invalid terminator", end.span);
    }
}

void Emitter::run() {
    if (body.stage != mir::Stage::Final)
        throw CompilerError("LLVM emission", "expected final MIR", body.span);
    begin();
    uint32_t index = 0;
    for (auto &bb : body.blocks) {
        ir.SetInsertPoint(blocks[index++]);
        for (auto &op : bb.instructions) {
            origin = op.span ? op.span : body.span;
            if (cg.debug) {
                ir.SetCurrentDebugLocation(cg.debug->location(op.span));
                if (op.code == Code::Live && slot(op.dest).symbol &&
                    cg.p.symbols[slot(op.dest).symbol].kind == front::SymbolKind::Local)
                    cg.debug->variable(ptr(op.dest), slot(op.dest), 0, ir.GetInsertBlock());
            }
            instruction(op);
        }
        origin = bb.end.span ? bb.end.span : body.span;
        if (cg.debug)
            ir.SetCurrentDebugLocation(cg.debug->location(bb.end.span));
        terminate(bb.end);
    }
}
} // namespace huc::backend

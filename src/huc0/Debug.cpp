#include "huc0/Debug.h"
#include "huc0/CodeGen.h"
#include "llvm/BinaryFormat/Dwarf.h"
#include "llvm/IR/DebugInfo.h"

namespace huc::backend {
using namespace llvm;
using namespace llvm::dwarf;
using front::TypeId;

DebugInfo::DebugInfo(CodeGen &cg) : cg(cg), builder(cg.module) {
    cg.module.addModuleFlag(Module::Warning, "Debug Info Version", DEBUG_METADATA_VERSION);
    cg.module.addModuleFlag(Module::Max, "Dwarf Version", 5);
    auto root = cg.p.graph.modules[cg.p.graph.root].syntax.id;
    // Use the C++ debugger expression dialect for HUC pointers, methods and
    // single inheritance. The producer identifies the actual compiler.
    unit = builder.createCompileUnit(
        DW_LANG_C_plus_plus_14, file(root), "HUC0", cg.options.level != OptimizationLevel::O0, "",
        0, "", DICompileUnit::FullDebug, 0, true, false, DICompileUnit::DebugNameTableKind::None);
}
DIFile *DebugInfo::file(FileId id) {
    if (!id)
        id = cg.p.graph.modules[cg.p.graph.root].syntax.id;
    auto &path = cg.sources[id].path;
    auto &result = files[id];
    if (!result)
        result = builder.createFile(path.filename().string(), path.parent_path().string());
    return result;
}
LineColumn DebugInfo::position(Span s) const {
    return s ? cg.sources[s.file].locate(s.begin) : LineColumn{};
}

DISubroutineType *DebugInfo::signature(const front::Signature &sig) {
    SmallVector<Metadata *, 8> types{type(sig.result)};
    for (auto id : sig.parameters)
        types.push_back(type(id));
    return builder.createSubroutineType(builder.getOrCreateTypeArray(types));
}

DIType *DebugInfo::type(TypeId id) {
    if (!id || id == front::void_type || id == front::never_type)
        return nullptr;
    auto [it, added] = types.try_emplace(id, nullptr);
    if (!added)
        return it->second;
    auto &out = it->second;
    auto &t = cg.types[id];
    auto bits = t.size * 8;
    auto flags = DINode::FlagZero;
    switch (t.kind) {
    case Kind::Function:
        if (t.slot())
            out = builder.createBasicType(t.name, 32, DW_ATE_unsigned);
        else
            out = builder.createPointerType(signature(t.signature), bits);
        break;
    case Kind::Enum: {
        auto &declaration = cg.p.symbols[t.declaration];
        auto *f = file(declaration.span.file);
        SmallVector<Metadata *> members;
        for (auto child : cg.p.definition(t.declaration).members) {
            auto &s = cg.p.symbols[cg.p.binding(child)];
            auto value = llvm::APInt(bits, s.value);
            members.push_back(builder.createEnumerator(
                s.name, t.is_signed ? static_cast<uint64_t>(value.getSExtValue()) : s.value,
                !t.is_signed));
        }
        out = builder.createEnumerationType(f, t.name, f, position(declaration.span).line, bits,
                                            t.align * 8, builder.getOrCreateArray(members),
                                            type(t.element), 0, declaration.qualified, true);
        break;
    }
    case Kind::Integer:
        out = builder.createBasicType(t.name, bits, t.is_signed ? DW_ATE_signed : DW_ATE_unsigned);
        break;
    case Kind::Bool:
        out = builder.createBasicType(t.name, bits, DW_ATE_boolean);
        break;
    case Kind::Float:
        out = builder.createBasicType(t.name, bits, DW_ATE_float);
        break;
    case Kind::Pointer:
        out = builder.createPointerType(type(t.element), bits);
        break;
    case Kind::Array: {
        auto *bound = builder.getOrCreateSubrange(0, static_cast<int64_t>(t.count));
        out = builder.createArrayType(bits, t.align * 8, type(t.element),
                                      builder.getOrCreateArray({bound}));
        break;
    }
    case Kind::Record: {
        auto span = t.declaration ? cg.p.symbols[t.declaration].span : Span{};
        auto *f = file(span.file);
        auto line = position(span).line;
        auto identity = t.declaration ? cg.p.symbols[t.declaration].qualified : t.name;
        auto record_flags = t.complete ? flags : DINode::FlagFwdDecl;
        auto *record =
            t.is_union ? builder.createUnionType(f, t.name, f, line, bits, t.align * 8,
                                                 record_flags, {}, 0, identity)
                       : builder.createStructType(f, t.name, f, line, bits, t.align * 8,
                                                  record_flags, nullptr, {}, 0, nullptr, identity);
        // A pointer type can be the first reference to a recursive
        // record. Give the record an identity now and resolve its
        // members after that pointer's debug type has been interned.
        out = record;
        if (t.complete)
            records.push_back(id);
        break;
    }
    default:
        break;
    }
    return out;
}

void DebugInfo::complete_record(TypeId id) {
    auto &t = cg.types[id];
    auto *record = cast<DICompositeType>(types.at(id));
    auto *f = record->getFile();
    SmallVector<Metadata *, 16> items;
    if (t.base)
        items.push_back(builder.createInheritance(record, type(t.base), 0, 0, DINode::FlagPublic));
    for (auto sym : t.fields) {
        auto &s = cg.p.symbols[sym];
        if (s.name.empty() || s.name == "_")
            continue;
        auto *elem = type(s.type);
        if (!elem)
            continue;
        auto line = position(s.span).line;
        if (s.attrs.bits) {
            items.push_back(builder.createBitFieldMemberType(record, s.name, f, line, *s.attrs.bits,
                                                             s.bit_offset, (s.bit_offset / 8) * 8,
                                                             DINode::FlagZero, elem));
        } else {
            items.push_back(builder.createMemberType(record, s.name, f, line,
                                                     cg.types[s.type].size * 8, s.alignment * 8,
                                                     s.bit_offset, DINode::FlagZero, elem));
        }
    }
    builder.replaceArrays(record, builder.getOrCreateArray(items));
    builder.retainType(record);
    types[id] = record;
}

DILocalScope *DebugInfo::scope(Span span) {
    for (auto it = scopes.rbegin(); it != scopes.rend(); ++it)
        if (it->range.file == span.file && span.begin >= it->range.begin &&
            span.begin < it->range.end)
            return it->context;
    return current;
}
void DebugInfo::walk(syntax::StmtId id, DILocalScope *parent) {
    if (!id)
        return;
    auto &stmt = cg.p.tree.statements[id];
    if (stmt.kind == syntax::Stmt::Block || stmt.kind == syntax::Stmt::For) {
        auto loc = position(stmt.span);
        parent = builder.createLexicalBlock(parent, file(stmt.span.file), loc.line, loc.column);
        scopes.push_back({stmt.span, parent});
    }
    for (auto child : stmt.statements)
        walk(child, parent);
    for (auto &arm : stmt.arms)
        walk(arm.body, parent);
    walk(stmt.body, parent);
    walk(stmt.otherwise, parent);
}
void DebugInfo::begin(Function *fn, const mir::Body &body) {
    current = nullptr;
    scopes.clear();
    if (!body.symbol)
        return;
    auto &s = cg.p.symbols[body.symbol];
    auto *f = file(body.span.file);
    auto line = position(body.span).line;
    auto flags = DISubprogram::SPFlagDefinition;
    if (fn->hasLocalLinkage())
        flags |= DISubprogram::SPFlagLocalToUnit;
    if (cg.options.level != OptimizationLevel::O0)
        flags |= DISubprogram::SPFlagOptimized;
    current = builder.createFunction(f, s.name, fn->getName(), f, line,
                                     signature(cg.types[s.type].signature), line,
                                     DINode::FlagPrototyped, flags);
    fn->setSubprogram(current);
    walk(cg.p.definition(body.symbol).body, current);
}
DebugLoc DebugInfo::location(Span span) {
    if (!current || !span)
        return {};
    auto loc = position(span);
    return DILocation::get(cg.ctx, loc.line, loc.column, scope(span));
}
void DebugInfo::variable(Value *address, const mir::Place &p, unsigned arg, BasicBlock *block) {
    if (!current || !p.symbol)
        return;
    auto &sym = cg.p.symbols[p.symbol];
    auto *f = file(sym.span.file);
    auto line = position(sym.span).line;
    auto *ty = type(sym.type);
    DILocalVariable *var;
    if (arg)
        var = builder.createParameterVariable(current, sym.name, arg, f, line, ty, true);
    else
        var = builder.createAutoVariable(scope(sym.span), sym.name, f, line, ty, true,
                                         DINode::FlagZero, p.align * 8);
    builder.insertDeclare(address, var, builder.createExpression(), location(sym.span).get(),
                          block);
}
DebugLoc DebugInfo::entry(Function *fn) {
    auto pos = cg.p.definition(cg.p.entry).name.span;
    auto *f = file(pos.file);
    auto line = position(pos).line;
    auto flags = DISubprogram::SPFlagDefinition;
    if (cg.options.level != OptimizationLevel::O0)
        flags |= DISubprogram::SPFlagOptimized;
    auto *sp = builder.createFunction(f, "__huc_entry", "main", f, line,
                                      signature(cg.types[cg.p.symbols[cg.p.entry].type].signature),
                                      line, DINode::FlagArtificial, flags);
    fn->setSubprogram(sp);
    return DILocation::get(cg.ctx, line, 0, sp);
}
void DebugInfo::finish() {
    for (auto id : cg.p.globals) {
        auto &s = cg.p.symbols[id];
        auto *g = cg.global(id);
        g->addDebugInfo(builder.createGlobalVariableExpression(
            unit, s.name, g->getName(), file(s.span.file), position(s.span).line, type(s.type),
            true, true, nullptr, nullptr, nullptr, s.alignment * 8));
    }
    // Resolving a field can discover another record.
    for (size_t i = 0; i < records.size(); ++i)
        complete_record(records[i]);
    builder.finalize();
}
} // namespace huc::backend

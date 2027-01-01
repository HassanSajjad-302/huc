#include "clang/AST/ASTContext.h"
#include "clang/AST/Attr.h"
#include "clang/AST/RecordLayout.h"
#include "clang/Basic/SourceManager.h"
#include "clang/Internal.h"
#include "clang/Lex/Preprocessor.h"
#include <algorithm>

namespace huc::foreign {
using namespace clang;

unsigned UnitState::block(SourceLocation loc) const {
    if (!ci || !ci->hasSourceManager() || loc.isInvalid())
        return 0;
    auto &sm = ci->getSourceManager();
    loc = sm.getExpansionLoc(loc);
    while (loc.isValid() && !sm.isLoadedSourceLocation(loc)) {
        if (auto it = blocks.find(sm.getFilename(loc).str()); it != blocks.end())
            return it->second;
        loc = sm.getIncludeLoc(sm.getFileID(loc));
    }
    return 0;
}
Span UnitState::location(SourceLocation loc) const {
    auto index = block(loc);
    if (!index)
        return {};
    auto place = input.blocks.at(index - 1);
    auto &sm = ci->getSourceManager();
    loc = sm.getExpansionLoc(loc);
    while (loc.isValid() && !blocks.contains(sm.getFilename(loc).str()))
        loc = sm.getIncludeLoc(sm.getFileID(loc));
    if (loc.isInvalid())
        return place;
    auto off = sm.getFileOffset(loc);
    if (off >= prefix[index - 1])
        place.begin += std::min<unsigned>(off - prefix[index - 1], place.end - place.begin);
    place.end = std::min(place.end, place.begin + 1);
    return place;
}

// Only report a declaration range when the actual name is present in
// the HUC buffer. A header inclusion or a macro expansion may instead
// have a useful diagnostic position but no editable identifier here.
static Span identifier(const Sources &sources, const UnitState &unit, const NamedDecl *decl) {
    if (!decl->getIdentifier() || decl->getLocation().isMacroID())
        return {};
    auto span = unit.location(decl->getLocation());
    auto name = decl->getName();
    if (!span || !name.size())
        return {};
    auto &buffer = *sources[span.file].buffer;
    if (span.begin > buffer.size() ||
        !std::string_view(buffer).substr(span.begin).starts_with(name.str()))
        return {};
    span.end = span.begin + name.size();
    return span;
}

static std::string key(const NamedDecl *nd) {
    auto name = nd->getNameAsString();
    if (auto *tag = llvm::dyn_cast<TagDecl>(nd))
        return tag->getKindName().str() + "_" + name;
    return name;
}

void UnitState::record(clang::Decl *d, bool final) {
    auto *nd = llvm::dyn_cast<NamedDecl>(d);
    if (!nd || nd->isInvalidDecl() || nd->isFromASTFile())
        return;
    for (auto *context = nd->getDeclContext(); context; context = context->getParent())
        if (context->isFunctionOrMethod())
            return;
    unsigned k = final ? UINT32_MAX : block(nd->getLocation());
    if (!k)
        return;
    if (auto *tag = llvm::dyn_cast<TagDecl>(nd)) {
        if (tag->isCompleteDefinition())
            definitions.try_emplace(tag->getCanonicalDecl(), k);
        if (auto *e = llvm::dyn_cast<EnumDecl>(tag))
            for (auto *entry : e->enumerators())
                record(entry);
    }
    if (!nd->getIdentifier())
        return;
    QualType type;
    if (auto *v = llvm::dyn_cast<ValueDecl>(nd))
        type = v->getType();
    else if (auto *t = llvm::dyn_cast<TypeDecl>(nd))
        type = ci->getASTContext().getTypeDeclType(t);
    else
        return;
    // A later tentative definition may mutate the same VarDecl. Keep the
    // QualType at this boundary, not just a pointer to the declaration.
    auto &history = facts[key(nd)];
    if (!history.empty() && history.back().decl == nd && history.back().block == k)
        return;
    history.push_back({nd, type, k});
}

// A unit can use the record of an import without declaring it again. Such
// a record has the identity that it got in the unit that declared it.
const std::string *Session::Impl::identity(const UnitState &u, const RecordDecl *record) const {
    auto *tag = record->getCanonicalDecl();
    if (auto known = u.identities.find(tag); known != u.identities.end())
        return &known->second;
    auto *module = tag->getOwningModule();
    if (!module || !tag->getIdentifier())
        return nullptr;
    auto owner = std::find_if(units.begin(), units.end(), [&](auto &unit) {
        return unit->module == module->getTopLevelModuleName();
    });
    if (owner == units.end() || owner->get() == &u)
        return nullptr;
    auto declared = (*owner)->facts.find(key(tag));
    if (declared == (*owner)->facts.end())
        return nullptr;
    // A C variable called struct_A can share this history with struct A.
    for (auto &fact : declared->second)
        if (auto *original = llvm::dyn_cast<RecordDecl>(fact.decl)) {
            auto found = (*owner)->identities.find(original->getCanonicalDecl());
            if (found != (*owner)->identities.end())
                return &found->second;
        }
    return nullptr;
}

TypeId Session::Impl::convert(UnitState &u, QualType q) {
    if (q.isNull())
        return {};
    auto &ctx = u.ci->getASTContext();
    auto canonical = q.getCanonicalType().getUnqualifiedType();
    auto *t = canonical.getTypePtr();
    // Keep the written type through typedefs and callbacks. A typedef can
    // lower the alignment of a pointee. The ABI still uses canonical types.
    auto *spelling = q.getLocalUnqualifiedType().getTypePtr();
    if (auto entry = u.types.find(spelling); entry != u.types.end())
        return entry->second;
    if (auto *record = t->getAsRecordDecl(); record && !record->getDefinition()) {
        if (auto *found = identity(u, record)) {
            auto def = record_definitions.find(*found);
            if (def != record_definitions.end()) {
                auto id = convert(*def->second.unit, def->second.type);
                u.types.emplace(spelling, id);
                return id;
            }
        }
    }
    auto id = types.add();
    u.types.emplace(spelling, id);
    raw_types.push_back({&u, canonical});
    auto &ty = types[id];
    ty.spelling = canonical.getAsString();
    ty.completed = {u.id, 0};
    if (t->isVoidType()) {
        ty.kind = Kind::Void;
        return id;
    }
    if (auto *fn = spelling->getAs<FunctionProtoType>()) {
        if (fn->getCallConv() != CC_C)
            return id;
        ty.kind = Kind::Function;
        ty.element = convert(u, fn->getReturnType());
        ty.variadic = fn->isVariadic();
        ty.no_return = fn->getNoReturnAttr();
        for (auto param : fn->param_types())
            ty.params.push_back(convert(u, param));
        return id;
    }
    if (auto *ptr = spelling->getAs<clang::PointerType>()) {
        auto to = ptr->getPointeeType();
        if (!to->isIncompleteType() && !to->isFunctionType() &&
            ctx.getTypeAlignInChars(to) < ctx.getTypeAlignInChars(to.getCanonicalType()))
            return id;
        ty.kind = Kind::Pointer;
        ty.element = convert(u, to);
        ty.read_only = to.isConstQualified();
    } else if (auto *ar = ctx.getAsArrayType(q)) {
        ty.kind = Kind::Array;
        ty.element = convert(u, ar->getElementType());
        if (auto *fixed = llvm::dyn_cast<ConstantArrayType>(ar))
            ty.count = fixed->getSize().getLimitedValue();
    } else if (auto *rt = t->getAs<clang::RecordType>()) {
        auto *decl = rt->getDecl();
        ty.kind = Kind::Record;
        ty.is_union = decl->isUnion();
        ty.spelling = key(decl);
        // An anonymous record has no struct_ or union_ name in HUC.
        // Keep a C typedef as its printable spelling when one exists.
        if (!decl->getIdentifier())
            if (auto *alias = decl->getTypedefNameForAnonDecl())
                ty.spelling = alias->getNameAsString();
        auto &sm = ctx.getSourceManager();
        auto pos = sm.getExpansionLoc(decl->getLocation());
        if (auto *known = identity(u, decl))
            ty.identity = *known;
        else if (pos.isValid())
            ty.identity = sm.getFilename(pos).str() + "#" + std::to_string(sm.getFileOffset(pos)) +
                          "#" + ty.spelling;
        auto *complete = decl->getDefinition();
        if (!complete) {
            ty.completed.block = UINT32_MAX;
            return id;
        }
        if (auto it = u.definitions.find(decl->getCanonicalDecl()); it != u.definitions.end())
            ty.completed.block = it->second;
        ty.declaration = identifier(sources, u, complete);
        auto &layout = ctx.getASTRecordLayout(complete);
        for (auto *field : complete->fields()) {
            auto ft = field->getType();
            Field f{field->getNameAsString(), convert(u, ft),
                    layout.getFieldOffset(field->getFieldIndex())};
            f.declaration = identifier(sources, u, field);
            f.fixed = ft.isConstQualified();
            f.anonymous = field->isAnonymousStructOrUnion();
            f.is_volatile = ft.isVolatileQualified();
            if (field->isBitField())
                f.width = field->getBitWidthValue();
            ty.fields.push_back(std::move(f));
        }
    } else if (t->isAtomicType() || t->isBitIntType())
        return id;
    else if (t->isBooleanType())
        ty.kind = Kind::Bool;
    else if (t->isSpecificBuiltinType(BuiltinType::Char_S) ||
             t->isSpecificBuiltinType(BuiltinType::Char_U))
        ty.kind = Kind::Char;
    else if (t->isSignedIntegerOrEnumerationType())
        ty.kind = Kind::Signed;
    else if (t->isUnsignedIntegerOrEnumerationType())
        ty.kind = Kind::Unsigned;
    else if (t->isRealFloatingType())
        ty.kind = Kind::Float;
    // An array without a length has an alignment, but no size.
    const bool layout = t->isIncompleteArrayType() || !t->isIncompleteType();
    if (ty.kind != Kind::Invalid && layout && !t->isVariablyModifiedType()) {
        ty.size = ctx.getTypeSizeInChars(canonical).getQuantity();
        ty.align = ctx.getTypeAlignInChars(canonical).getQuantity();
    }
    return id;
}

bool Session::complete(TypeId id, Position where) const {
    auto &t = type(id);
    if (t.kind == Kind::Array)
        return t.count && complete(t.element, where);
    if (t.kind != Kind::Record)
        return true;
    if (!t.defined_record())
        return false;
    if (impl_->record_definitions.contains(t.identity)) {
        auto &view = impl_->unit(where.unit).complete_tags;
        auto it = view.find(t.identity);
        return it != view.end() && it->second <= where.block;
    }
    return t.completed.unit != where.unit || t.completed.block <= where.block;
}

DeclId Session::lookup(Position pos, std::string_view name, Span use, bool diagnose) {
    auto &s = *impl_;
    auto &origin = s.unit(pos.unit);
    if (!origin.loaded)
        return {};
    const Fact *found = nullptr;
    UnitState *u = &origin;
    Span later;
    bool conflict = false;
    auto search = [&](UnitState &unit, uint32_t boundary) {
        auto it = unit.facts.find(name);
        if (it == unit.facts.end())
            return;
        for (auto &fact : it->second) {
            if (fact.block > boundary) {
                if (!later)
                    later = unit.location(fact.decl->getLocation());
                continue;
            }
            if (found && llvm::isa<TagDecl>(found->decl) != llvm::isa<TagDecl>(fact.decl)) {
                conflict = true;
                return;
            }
            found = &fact;
            u = &unit;
        }
    };
    for (auto dep : s.imports(origin))
        search(s.unit(dep), UINT32_MAX);
    search(origin, pos.block);
    if (conflict) {
        if (diagnose)
            s.diagnostics.report(D::err_c_tag, use, {std::string(name)});
        return {};
    }
    if (!found) {
        if (diagnose) {
            auto &msg = s.diagnostics.report(D::err_c_name, use, {std::string(name)});
            if (later)
                msg.note(D::note_declaration, later, {std::string(name)});
            if (macro(pos, name))
                msg.note(D::note_c_macro, use, {std::string(name)});
        }
        return {};
    }
    auto *nd = found->decl;
    auto loc = u->location(nd->getLocation());
    if ((llvm::isa<VarDecl>(nd) || llvm::isa<FunctionDecl>(nd)) && !nd->isExternallyVisible() &&
        u != &origin) {
        if (diagnose)
            s.diagnostics.report(D::err_c_static_owner, use, {std::string(name), u->input.name})
                .note(D::note_declaration, loc, {std::string(name)});
        return {};
    }
    // A static weakref names another symbol and supplies no private
    // definition. Treating it as static storage can fold a null test away.
    if (nd->getMostRecentDecl()->hasAttr<WeakRefAttr>()) {
        if (diagnose)
            s.diagnostics.report(D::err_unsupported, use, {"C weakref", "direct HUC access"})
                .explain("use a C helper or declare the target itself weak")
                .note(D::note_source, loc);
        return {};
    }
    auto q = found->type;
    Decl result{Entity::Type, std::string(name), s.convert(*u, q), u->id};
    result.span = identifier(s.sources, *u, nd);
    if (!result.span)
        result.span = loc;
    result.fixed = q.isConstQualified();
    result.is_volatile = q.isVolatileQualified();
    result.alias = nd->getMostRecentDecl()->hasAttr<AliasAttr>();
    if (auto *fn = llvm::dyn_cast<FunctionDecl>(nd)) {
        if (!fn->isExternallyVisible() && !fn->hasBody() && !result.alias) {
            if (diagnose)
                s.diagnostics.report(D::err_c_static_definition, use, {std::string(name)})
                    .note(D::note_declaration, loc, {std::string(name)});
            return {};
        }
        result.kind = Entity::Function;
        result.no_return = fn->isNoReturn();
        result.returns_twice = fn->hasAttr<ReturnsTwiceAttr>();
    } else if (auto *v = llvm::dyn_cast<EnumConstantDecl>(nd)) {
        result.kind = Entity::Constant;
        result.constant = v->getInitVal().extOrTrunc(64).getZExtValue();
    } else if (auto *var = llvm::dyn_cast<VarDecl>(nd)) {
        result.kind = Entity::Global;
        result.alignment = u->ci->getASTContext().getDeclAlign(var).getQuantity();
        result.thread_local_storage = var->getTLSKind() != VarDecl::TLS_None;
    }
    if ((result.kind == Entity::Function || result.kind == Entity::Global) &&
        nd->isExternallyVisible()) {
        result.link_name = link_name(nd);
        auto &binding = s.linkage.at(result.link_name);
        if (binding.conflict) {
            if (diagnose)
                s.diagnostics.report(D::err_c_conflict, use, {result.link_name, origin.input.name})
                    .note(D::note_declaration, binding.first, {result.link_name})
                    .note(D::note_declaration, binding.conflict, {result.link_name});
            return {};
        }
        result.weak = binding.optional;
        result.alias |= binding.alias;
    }
    auto id = s.decls.add(std::move(result));
    s.raw_decls.push_back(nd);
    return id;
}
} // namespace huc::foreign

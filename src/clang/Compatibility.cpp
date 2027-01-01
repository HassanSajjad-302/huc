#include "clang/AST/ASTContext.h"
#include "clang/AST/ASTStructuralEquivalence.h"
#include "clang/AST/Attr.h"
#include "clang/AST/ODRHash.h"
#include "clang/AST/RecordLayout.h"
#include "clang/Basic/SourceManager.h"
#include "clang/Internal.h"
#include "clang/Lex/Preprocessor.h"
#include <algorithm>

namespace huc::foreign {
using namespace clang;

std::string link_name(const NamedDecl *decl) {
    if (auto *label = decl->getMostRecentDecl()->getAttr<AsmLabelAttr>())
        return label->getLabel().str();
    return decl->getNameAsString();
}

namespace {
struct Binding {
    UnitState *owner;
    const Fact *fact;
    Span location() const { return owner->location(fact->decl->getLocation()); }
};

bool equivalent(const Binding &left, const Binding &right) {
    auto &a = left.owner->ci->getASTContext();
    auto &b = right.owner->ci->getASTContext();
    auto l = left.fact->type, r = right.fact->type;
    if (&a == &b)
        return a.hasSameType(l, r);
    StructuralEquivalenceContext::NonEquivalentDeclSet different;
    StructuralEquivalenceContext ctx(a.getLangOpts(), a, b, different,
                                     StructuralEquivalenceKind::Default, false, false);
    auto layouts = [&](const StructuralEquivalenceContext &comparison) {
        // Inspect nested records as well as the outer record. A packing
        // change inside one member can preserve the size of its parent.
        for (auto [lhs, rhs] : comparison.VisitedDecls) {
            auto *x = llvm::dyn_cast<RecordDecl>(lhs);
            auto *y = llvm::dyn_cast<RecordDecl>(rhs);
            if (!x || !y)
                continue;
            auto first = left.owner->identities.find(x->getCanonicalDecl());
            auto second = right.owner->identities.find(y->getCanonicalDecl());
            if (first != left.owner->identities.end() && second != right.owner->identities.end() &&
                first->second != second->second)
                return false;
            x = x->getDefinition();
            y = y->getDefinition();
            if (!x || !y)
                continue;
            auto &u = a.getASTRecordLayout(x);
            auto &v = b.getASTRecordLayout(y);
            if (u.getSize() != v.getSize() || u.getAlignment() != v.getAlignment() ||
                u.getFieldCount() != v.getFieldCount() ||
                x->getMaxAlignment() != y->getMaxAlignment())
                return false;
            auto f = x->field_begin(), g = y->field_begin();
            for (unsigned i = 0; i < u.getFieldCount(); ++i, ++f, ++g)
                if (u.getFieldOffset(i) != v.getFieldOffset(i) ||
                    (*f)->getMaxAlignment() != (*g)->getMaxAlignment())
                    return false;
        }
        return true;
    };
    if (ctx.IsEquivalent(l, r))
        return layouts(ctx);
    // Clang's C23 redefinition check rejects forward-declared records,
    // including opaque pointees in FILE. Use Clang's cross-unit matching
    // rule for that case only. This never changes the C parsing mode.
    auto opaque = [](auto pair) {
        auto [x, y] = pair;
        return llvm::isa<RecordDecl>(x) && llvm::isa<RecordDecl>(y) &&
               (!llvm::cast<RecordDecl>(x)->getDefinition() ||
                !llvm::cast<RecordDecl>(y)->getDefinition());
    };
    if (!std::any_of(ctx.VisitedDecls.begin(), ctx.VisitedDecls.end(), opaque))
        return false;
    LangOptions compatible = a.getLangOpts();
    compatible.C23 = false;
    StructuralEquivalenceContext::NonEquivalentDeclSet rejected;
    StructuralEquivalenceContext cross_unit(compatible, a, b, rejected,
                                            StructuralEquivalenceKind::Default, false, false);
    return cross_unit.IsEquivalent(l, r) && layouts(cross_unit);
}

// A later declaration in this C unit can supply weak linkage to an
// earlier one. A weak attribute inherited solely from an imported unit
// does not make a plain declaration in this unit weak.
bool optional_symbol(const UnitState &unit, const ValueDecl &decl) {
    if (!decl.isWeak())
        return false;
    if (auto *attr = decl.getMostRecentDecl()->getAttr<WeakAttr>(); attr && attr->isInherited()) {
        auto &sm = unit.ci->getSourceManager();
        if (sm.isLoadedSourceLocation(sm.getExpansionLoc(attr->getLocation())))
            return false;
    }
    if (auto *fn = llvm::dyn_cast<FunctionDecl>(&decl))
        return !fn->isDefined();
    return llvm::cast<VarDecl>(decl).hasDefinition() == VarDecl::DeclarationOnly;
}

auto origin(const Binding &b) {
    auto &sm = b.owner->ci->getSourceManager();
    auto loc = sm.getExpansionLoc(b.fact->decl->getLocation());
    return std::pair{sm.getFilename(loc), sm.getFileOffset(loc)};
}

// The same private helper can arrive through a common header. Its source
// position alone cannot establish equality: macros may change the body
// without changing either its type or its spelling in the header.
unsigned internal_hash(const NamedDecl *decl) {
    ODRHash hash;
    if (auto *fn = llvm::dyn_cast<FunctionDecl>(decl))
        hash.AddFunctionDecl(fn);
    else if (auto *initial = llvm::cast<VarDecl>(decl)->getAnyInitializer())
        hash.AddStmt(initial);
    return hash.CalculateHash();
}

bool compatible(const Binding &a, const Binding &b) {
    auto *l = a.fact->decl, *r = b.fact->decl;
    if (l == r)
        return true;
    if (l->getKind() != r->getKind())
        return false;
    if (auto *record = llvm::dyn_cast<RecordDecl>(l)) {
        auto *other = llvm::cast<RecordDecl>(r);
        return a.owner->identities.at(record->getCanonicalDecl()) ==
               b.owner->identities.at(other->getCanonicalDecl());
    }
    if (auto *e = llvm::dyn_cast<EnumConstantDecl>(l)) {
        if (!llvm::APSInt::isSameValue(e->getInitVal(),
                                       llvm::cast<EnumConstantDecl>(r)->getInitVal()))
            return false;
    }
    if (llvm::isa<FunctionDecl, VarDecl>(l)) {
        if (l->isExternallyVisible() != r->isExternallyVisible())
            return false;
        if (!l->isExternallyVisible() &&
            (origin(a) != origin(b) || internal_hash(l) != internal_hash(r)))
            return false;
        if (link_name(l) != link_name(r))
            return false;
    }
    return equivalent(a, b);
}

// A tag spelling in HUC (struct_file) can also be an ordinary C name.
// Keep C's two namespaces distinct until a HUC user actually asks for it.
using Key = std::pair<bool, std::string>;
using Names = std::map<Key, Binding>;
Names declarations(UnitState &unit) {
    Names out;
    for (auto &[key, history] : unit.facts)
        for (auto &fact : history) {
            auto *nd = fact.decl;
            out[{llvm::isa<TagDecl>(nd), nd->getNameAsString()}] = {&unit, &fact};
        }
    return out;
}

std::string family(const RecordDecl &record) {
    return record.getKindName().str() + "_" + record.getNameAsString();
}

// The names that two units declare differently, in order.
std::vector<Key> conflicts(const Names &left, const Names &right) {
    std::vector<Key> out;
    auto l = left.begin(), r = right.begin();
    while (l != left.end() && r != right.end()) {
        if (l->first < r->first)
            ++l;
        else if (r->first < l->first)
            ++r;
        else {
            if (!compatible(l->second, r->second))
                out.push_back(l->first);
            ++l, ++r;
        }
    }
    return out;
}
} // namespace

void Session::Impl::record_linkage(UnitState &unit) {
    for (auto &[name, history] : unit.facts)
        for (auto &fact : history) {
            auto *nd = fact.decl;
            if (!llvm::isa<FunctionDecl, VarDecl>(nd) || !nd->isExternallyVisible())
                continue;
            auto *var = llvm::dyn_cast<VarDecl>(nd);
            auto kind = !var                                     ? Linkage::Function
                        : var->getTLSKind() == VarDecl::TLS_None ? Linkage::Object
                                                                 : Linkage::ThreadLocal;
            auto [it, added] = linkage.try_emplace(link_name(nd));
            auto &binding = it->second;
            if (added) {
                binding.kind = kind;
                binding.first = unit.location(nd->getLocation());
            } else if (binding.kind != kind && !binding.conflict)
                binding.conflict = unit.location(nd->getLocation());
            binding.optional &= optional_symbol(unit, *llvm::cast<ValueDecl>(nd));
            binding.alias |= nd->hasAttr<AliasAttr>();
        }
}

void Session::check_imports() {
    auto &s = *impl_;
    std::vector<Names> names(s.units.size());
    std::map<std::string, std::vector<Binding>> families;
    for (auto &u : s.units)
        if (u->loaded) {
            auto &local = names[u->id.index] = declarations(*u);
            for (auto &[key, b] : local)
                if (auto *record = llvm::dyn_cast<RecordDecl>(b.fact->decl))
                    families[family(*record)].push_back(b);
        }
    // A forward declaration cannot bridge two incompatible complete
    // definitions, even if the definitions live behind private imports.
    for (auto &[tag, records] : families) {
        std::vector<Binding> definitions;
        for (auto &b : records) {
            auto *record = llvm::cast<RecordDecl>(b.fact->decl);
            if (!record->getDefinition())
                continue;
            auto pos = std::find_if(definitions.begin(), definitions.end(),
                                    [&](auto &candidate) { return equivalent(b, candidate); });
            auto identity = tag + "#" + std::to_string(pos - definitions.begin());
            if (pos == definitions.end()) {
                definitions.push_back(b);
                s.record_definitions.emplace(identity, CppType{b.owner, b.fact->type});
            }
            auto *key = record->getCanonicalDecl();
            b.owner->identities[key] = identity;
            auto at = b.owner->definitions.find(key);
            b.owner->complete_tags[identity] = at == b.owner->definitions.end() ? 0 : at->second;
        }
        for (auto &b : records) {
            auto *record = llvm::cast<RecordDecl>(b.fact->decl);
            if (!record->getDefinition())
                b.owner->identities[record->getCanonicalDecl()] =
                    tag + (definitions.size() > 1 ? "#opaque" : "#0");
        }
    }

    // A record without a body conflicts with a complete one when the program has several
    // definitions. Then another definition is the place to look at.
    auto place = [&](const Binding &b, const Binding &other) {
        auto *record = llvm::dyn_cast<RecordDecl>(b.fact->decl);
        auto *whole = llvm::dyn_cast<RecordDecl>(other.fact->decl);
        if (record && whole && record->getTagKind() == whole->getTagKind() &&
            !record->getDefinition() && whole->getDefinition()) {
            auto &known = other.owner->identities.at(whole->getCanonicalDecl());
            for (auto &candidate : families.at(family(*record))) {
                auto *decl = llvm::cast<RecordDecl>(candidate.fact->decl);
                if (decl->getDefinition() &&
                    candidate.owner->identities.at(decl->getCanonicalDecl()) != known)
                    return candidate.location();
            }
        }
        return b.location();
    };

    // Most importers see the same few units. Compare each pair once.
    std::map<std::pair<UnitId, UnitId>, std::vector<Key>> compared;
    for (auto &current : s.units) {
        if (!current->loaded || current->input.imports.empty())
            continue;
        std::vector<std::pair<UnitId, Span>> visible;
        std::set<UnitId> seen;
        auto include = [&](UnitId id, Span site) {
            auto &own = names[id.index];
            if (s.diagnostics.stopped() || own.empty())
                return;
            // The first unit that declares a name speaks for it.
            const Key *name = nullptr;
            std::pair<UnitId, Span> prior;
            for (auto it = visible.begin(); it != visible.end(); ++it) {
                auto [pair, added] = compared.try_emplace({it->first, id});
                if (added)
                    pair->second = conflicts(names[it->first.index], own);
                for (auto &key : pair->second)
                    if ((!name || key < *name) &&
                        std::none_of(visible.begin(), it, [&](auto &earlier) {
                            return names[earlier.first.index].contains(key);
                        })) {
                        name = &key;
                        prior = *it;
                    }
            }
            visible.emplace_back(id, site);
            if (!name)
                return;
            auto &a = names[prior.first.index].at(*name), &b = own.at(*name);
            auto first = place(a, b), second = place(b, a);
            auto &msg = s.diagnostics.report(D::err_c_conflict, site ? site : second,
                                             {name->second, current->input.name});
            msg.note(D::note_declaration, first, {name->second});
            msg.note(D::note_declaration, second, {name->second});
            if (prior.second)
                msg.note(D::note_import, prior.second, {s.unit(prior.first).input.name});
        };
        auto visit = [&](auto &&visit, UnitId id, Span site) -> void {
            if (!seen.insert(id).second)
                return;
            auto &unit = s.unit(id);
            for (auto &edge : unit.input.imports)
                if (edge.reexport)
                    visit(visit, edge.unit, site);
            include(id, site);
            for (auto &[tag, identity] : unit.identities)
                if (unit.definitions.contains(tag))
                    current->complete_tags[identity] = 0;
        };
        for (auto &edge : current->input.imports)
            visit(visit, edge.unit, edge.source);
        include(current->id, {});
    }
}

bool Session::keyword(std::string_view name) const {
    auto &ci = *impl_->units.front()->ci;
    return ci.getPreprocessor().getIdentifierTable().get(name).isKeyword(ci.getLangOpts());
}

bool Session::macro(Position pos, std::string_view name) const {
    auto &s = *impl_;
    auto &from = s.unit(pos.unit);
    auto test = [&](UnitState &unit, uint32_t boundary) -> std::optional<bool> {
        auto it = unit.macros.find(name);
        if (it == unit.macros.end())
            return {};
        for (auto i = it->second.rbegin(); i != it->second.rend(); ++i)
            if (i->first <= boundary)
                return i->second;
        return {};
    };
    // An empty unit sees the same predefined macros, up to the first
    // C block. Its imports are still those of the requesting module.
    if (auto active = from.ci ? test(from, pos.block) : test(*s.units.front(), 0))
        return *active;
    for (auto id : s.imports(from))
        if (test(s.unit(id), UINT32_MAX).value_or(false))
            return true;
    return false;
}

std::vector<External> Session::external(std::string_view name) {
    std::vector<External> matches;
    for (auto &u : impl_->units) {
        if (!u->loaded)
            continue;
        for (auto &[key, history] : u->facts)
            for (auto &fact : history) {
                auto *nd = fact.decl;
                if (!llvm::isa<FunctionDecl, VarDecl>(nd) || !nd->isExternallyVisible() ||
                    link_name(nd) != name)
                    continue;
                auto &out = matches.emplace_back();
                out.declaration = u->location(nd->getLocation());
                if (auto *fn = llvm::dyn_cast<FunctionDecl>(nd)) {
                    out.function = true;
                    out.type = impl_->convert(*u, fact.type);
                    out.no_return = fn->isNoReturn();
                    out.definition =
                        fn->doesThisDeclarationHaveABody() &&
                        (!fn->isInlineSpecified() || fn->isInlineDefinitionExternallyVisible());
                }
            }
    }
    return matches;
}
} // namespace huc::foreign

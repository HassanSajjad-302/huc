#include "analysis/Session.h"
#include "huc/common/Numbers.h"

namespace huc {
namespace {
SymbolInfo::Kind category(const front::Program &p, const front::Symbol &s) {
    using Kind = SymbolInfo::Kind;
    using S = front::SymbolKind;
    auto &type = p.types[s.type];
    switch (s.kind) {
    case S::Type:
        if (type.kind == front::Kind::Enum)
            return Kind::Enum;
        return type.is_union ? Kind::Union : Kind::Structure;
    case S::Alias:
        return Kind::TypeAlias;
    case S::Function:
        return s.owner ? Kind::Method : Kind::Function;
    case S::Global:
        return Kind::Global;
    case S::Local:
        return Kind::Local;
    case S::Parameter:
        return Kind::Parameter;
    case S::Field:
        return Kind::Field;
    case S::Constant:
        return type.kind == front::Kind::Enum ? Kind::Enumerator : Kind::Constant;
    case S::Label:
        return Kind::Label;
    case S::Error:
        return Kind::Unknown;
    }
    return Kind::Unknown;
}
ControlFlow::Block::Exit exit_kind(mir::End kind) {
    using Exit = ControlFlow::Block::Exit;
    switch (kind) {
    case mir::End::Jump:
        return Exit::Jump;
    case mir::End::Branch:
        return Exit::Branch;
    case mir::End::Switch:
        return Exit::Switch;
    case mir::End::Return:
        return Exit::Return;
    case mir::End::Unreachable:
        return Exit::Unreachable;
    default:
        throw CompilerError("analysis", "unfinished control flow in a published function");
    }
}
} // namespace

SymbolInfo Analysis::State::describe(const Occurrence &entry) const {
    auto &s = program.symbols[entry.symbol];
    auto &type = program.types[entry.type];
    auto definition = s.definition ? program.tree.decls[s.definition].name.span : s.span;
    SymbolInfo info{s.name,     s.qualified,          type.name,  s.span,
                    definition, category(program, s), entry.span, entry.declaration};
    if (info.kind == SymbolInfo::Kind::Label || entry.type == front::error_type)
        info.type.clear();
    if (s.kind == front::SymbolKind::Constant && s.constant && type.size && type.size <= 8) {
        info.constant_value = Integer::from_bits(s.value, type.size * 8, type.is_signed).str();
        if (auto it = type.enumerators.find(s.value); it != type.enumerators.end())
            info.original = program.symbols[it->second].span;
    }
    return info;
}

std::optional<TypeLayout> Analysis::layout_at(FileId file, uint32_t offset) const {
    using K = TypeLayout::Kind;
    auto &p = state_->program;
    auto type = state_->type_at(file, offset);
    auto &t = p.types[type];
    if (!t.complete || !t.object())
        return {};
    if (t.kind == front::Kind::Record) {
        auto it = p.incomplete_uses.upper_bound({file, offset, UINT32_MAX});
        if (it != p.incomplete_uses.begin()) {
            auto &use = *std::prev(it);
            if (use.file == file && offset < use.end)
                return {};
        }
    }
    TypeLayout layout{t.name, K::Scalar, t.size, t.align};
    if (t.declaration)
        layout.declaration = p.symbols[t.declaration].span;
    else
        layout.declaration = t.foreign_declaration;
    auto describe = [&](front::SymbolId id) {
        auto &s = p.symbols[id];
        return state_->describe({id, s.type, s.span, true});
    };
    switch (t.kind) {
    case front::Kind::Array:
        layout.kind = K::Array;
        break;
    case front::Kind::Pointer:
        layout.kind = K::Pointer;
        break;
    case front::Kind::Function:
        layout.kind = K::Function;
        break;
    case front::Kind::Enum:
        layout.kind = K::Enum;
        layout.representation = p.types[t.element].name;
        for (auto member : p.definition(t.declaration).members)
            if (auto id = p.binding(member))
                layout.enumerators.push_back(describe(id));
        break;
    case front::Kind::Record: {
        layout.kind = t.is_union ? K::Union : K::Structure;
        // Each base starts at zero. Walk from the base outwards so tools
        // see declaration order, including when names are inherited.
        std::vector<front::TypeId> chain;
        for (auto owner = type; owner; owner = p.types[owner].base)
            chain.push_back(owner);
        for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
            for (auto member : p.types[*it].fields) {
                auto &s = p.symbols[member];
                if (!s.name.empty() && s.name != "_")
                    layout.fields.push_back({describe(member), s.bit_offset,
                                             std::min(s.alignment, t.align), s.attrs.bits});
            }
        }
        break;
    }
    default:
        break;
    }
    return layout;
}

std::optional<ControlFlow> Analysis::control_flow_at(FileId file, uint32_t offset) const {
    if (cancelled())
        return {};
    auto index = state_->queries().functions.innermost(file, offset);
    if (!index)
        return {};
    auto &body = state_->mir.bodies.at(*index);
    auto &fn = state_->program.symbols[body.symbol];
    ControlFlow flow{state_->describe(
        {body.symbol, fn.type, state_->program.definition(body.symbol).name.span, true})};
    for (auto &block : body.blocks) {
        auto &end = block.end;
        ControlFlow::Block view{exit_kind(end.kind), block.reachable, end.span};
        for (auto &op : block.instructions)
            if (op.span && (view.operations.empty() || view.operations.back() != op.span))
                view.operations.push_back(op.span);
        end.each_successor([&](mir::BlockId to) { view.successors.push_back({to.index}); });
        flow.blocks.add(std::move(view));
    }
    return flow;
}
} // namespace huc

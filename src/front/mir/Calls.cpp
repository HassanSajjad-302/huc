#include "front/mir/Builder.h"

namespace huc::mir {

SymbolId Builder::access_root(ExprId id) const {
    auto &e = tree.exprs[id];
    auto &h = p.expr(id);
    if (h.root)
        return h.root;
    if (h.op == Op::Field && !h.arrow)
        return access_root(e.args.front());
    if (h.op != Op::Deref && !(h.op == Op::Field && h.arrow))
        return {};
    auto operand = e.args.front();
    while (p.expr(operand).op == Op::Cast || p.expr(operand).op == Op::Old)
        operand = tree.exprs[operand].args.front();
    return p.expr(operand).op == Op::Address ? access_root(tree.exprs[operand].args.front())
                                             : SymbolId{};
}

// The two call restrictions recognize direct syntax only. A call consuming
// the pointer, or a pointer saved earlier into a variable, ends this search.
void Builder::inspect_call(ExprId id) {
    auto &e = tree.exprs[id];
    auto &h = p.expr(id);
    struct Borrow {
        SymbolId root;
        Span site;
        size_t index;
    };
    std::vector<Borrow> borrows, moves;
    if (h.member_call && p.symbols[h.symbol].borrowed()) {
        auto method = e.args[0];
        auto recv = tree.exprs[method].args[0];
        auto root = access_root(method);
        if (!p.expr(method).arrow)
            root = access_root(recv);
        if (root)
            borrows.push_back({root, span(recv), 0});
    }
    auto visit = [&](auto &&visit, ExprId arg, size_t index, bool direct) -> void {
        auto &a = p.expr(arg);
        auto &node = tree.exprs[arg];
        if (a.transfer == front::Transfer::Relocate && a.op == Op::Variable && a.root)
            moves.push_back({a.root, node.span, index});
        if (a.op == Op::Address && direct) {
            if (auto root = access_root(node.args.front()))
                borrows.push_back({root, node.span, index});
        }
        for (size_t j = 0; j < node.args.size(); ++j) {
            bool pass = direct && (a.op == Op::Cast || a.op == Op::Old ||
                                   (a.op == Op::Conditional && j != 0));
            visit(visit, node.args[j], index, pass);
        }
    };
    for (size_t i = 1; i < e.args.size(); ++i)
        visit(visit, e.args[i], i, true);
    for (auto &m : moves)
        for (auto &b : borrows)
            if (m.root == b.root && m.index != b.index) {
                auto &conflict = emit(Code::Conflict, b.site, body.bindings.at(m.root));
                conflict.bits = b.index == 0;
                conflict.related = m.site;
                break;
            }
}

PlaceId Builder::argument(ExprId id, TypeId param) {
    if (p.expr(id).op == Op::Old && !p.expr(id).convert_to) {
        auto slot = place(id);
        end_lifetime(slot, span(id));
        return slot;
    }
    auto slot = add(param, Storage::Argument, span(id));
    build(id, slot);
    return slot;
}
void Builder::invoke(SymbolId fn, PlaceId result, std::vector<PlaceId> args, Span site, int slot) {
    auto &call = emit(Code::Call, site, result);
    call.symbol = fn;
    call.signature = p.symbols[fn].type;
    call.slot = slot;
    call.args = std::move(args);
    if (types[call.signature].signature.result == front::never_type)
        end({End::Unreachable, site});
}
void Builder::call(ExprId id, PlaceId dest) {
    inspect_call(id);
    auto &e = tree.exprs[id];
    auto &h = p.expr(id);
    auto callee = e.args.front();
    auto sig = p.expr(callee).type;
    auto &signature = types[sig].signature;
    std::vector<PlaceId> args;
    PlaceId indirect_fn;
    if (!h.symbol)
        indirect_fn = value(callee);
    if (h.member_call) {
        auto recv = tree.exprs[callee].args.front();
        auto &f = p.symbols[h.symbol];
        auto param = signature.parameters[0];
        bool arrow = p.expr(callee).arrow;
        if (f.borrowed()) {
            if (arrow)
                args.push_back(value(recv));
            else
                args.push_back(address(place(recv), span(recv), param));
        } else if (arrow) {
            auto source = indirect(value(recv), span(recv));
            auto slot = add(param, Storage::Argument, span(recv));
            store(slot, source, span(recv), types[param].advanced, false);
            args.push_back(slot);
        } else
            args.push_back(argument(recv, param));
    }
    for (size_t i = 1; i < e.args.size(); ++i) {
        auto arg = e.args[i];
        auto param = args.size() < signature.parameters.size() ? signature.parameters[args.size()]
                                                               : p.expr(arg).result_type();
        args.push_back(argument(arg, param));
    }
    if (h.symbol)
        invoke(h.symbol, dest, std::move(args), e.span, h.dispatch ? p.symbols[h.symbol].slot : -1);
    else {
        auto &call = emit(Code::Call, e.span, dest, indirect_fn);
        call.signature = sig;
        call.args = std::move(args);
        if (signature.result == front::never_type)
            end({End::Unreachable, e.span});
    }
}

void Builder::construct(ExprId id, PlaceId dest) {
    inspect_call(id);
    auto &e = tree.exprs[id];
    auto init = p.expr(id).symbol;
    auto &f = p.symbols[init];
    auto &sig = types[f.type].signature;
    std::vector<PlaceId> args = {address(dest, e.span, sig.parameters.front())};
    for (size_t i = 1; i < e.args.size(); ++i) {
        auto child = e.args[i];
        auto param = sig.parameters[i];
        if (!f.attrs.fieldwise) {
            args.push_back(argument(child, param));
            continue;
        }
        auto sym = types[f.owner].members.at(p.symbols[f.params[i]].name);
        auto &rec = p.symbols[sym];
        auto target = field(dest, sym, span(child));
        if (rec.type == param && !rec.under_aligned && !rec.attrs.bits)
            build(child, target);
        else {
            auto input = argument(child, param);
            if (param == rec.type)
                store(target, input, span(child));
            else
                emit(Code::Convert, span(child), target, input);
        }
    }
    invoke(init, {}, std::move(args), e.span);
}
} // namespace huc::mir

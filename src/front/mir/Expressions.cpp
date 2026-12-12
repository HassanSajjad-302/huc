#include "front/mir/Builder.h"

namespace huc::mir {

PlaceId Builder::value(ExprId id) {
    auto &h = p.expr(id);
    if (h.place && types[h.type].aggregate() && !h.convert_to)
        return place(id);
    auto t = h.result_type();
    PlaceId result;
    if (types[t].object() || t == front::null_type)
        result = temporary(t, span(id), true);
    build(id, result);
    if (tracked(result)) {
        activate(result, span(id));
        temporaries.push_back(result);
    }
    return result;
}

void Builder::build(ExprId id, PlaceId dest) {
    Depth guard(*this, span(id));
    auto &h = p.expr(id);
    // A divergent arm has no result to bind, even when its sibling does.
    if (h.type == front::never_type)
        dest = {};
    if (h.convert_to && h.type != h.convert_to && h.type != front::never_type) {
        auto tmp = temporary(h.type, span(id));
        evaluate(id, tmp);
        emit(Code::Convert, span(id), dest, tmp);
    } else
        evaluate(id, dest);
}

void Builder::evaluate(ExprId id, PlaceId dest) {
    auto &e = tree.exprs[id];
    auto &h = p.expr(id);
    auto loc = e.span;
    if (h.type == front::never_type &&
        (e.kind == syntax::Expr::Unary || e.kind == syntax::Expr::Binary)) {
        // The operator is unreachable. Keep the preceding operands in
        // language order, with no fabricated value for the divergent one.
        for (auto arg : e.args) {
            value(arg);
            if (p.expr(arg).type == front::never_type)
                break;
        }
        return;
    }
    if (h.place) {
        auto source = place(id);
        store(dest, source, loc, types[h.type].advanced, h.exact);
        return;
    }
    switch (h.op) {
    case Op::Value:
    case Op::Layout:
        emit(Code::Value, loc, dest).bits = h.bits;
        break;
    case Op::String:
        emit(Code::String, loc, dest).text = h.bytes;
        break;
    case Op::Function: {
        auto &fn = emit(Code::Function, loc, dest);
        fn.symbol = h.symbol;
        fn.bits = h.bits;
        break;
    }
    case Op::Address: {
        auto source = place(e.args[0]);
        emit(Code::Address, loc, dest, source);
        break;
    }
    case Op::Unary:
    case Op::Cast: {
        auto operand = value(e.args[0]);
        emit(h.op == Op::Cast ? Code::Convert : Code::Unary, loc, dest, operand).text = e.op.text;
        break;
    }
    case Op::Binary: {
        auto a = value(e.args[0]);
        if (e.op.text == "&&" || e.op.text == "||") {
            auto right = block(), skip = block(), merge = block();
            bool is_or = e.op.text == "||";
            branch(a, is_or ? skip : right, is_or ? right : skip, e.op.span);
            current = skip;
            emit(Code::Value, loc, dest).bits = is_or;
            jump(merge, loc);
            current = right;
            auto b = value(e.args[1]);
            if (open())
                emit(Code::Convert, loc, dest, b);
            jump(merge, loc);
            current = merge;
        } else {
            auto b = value(e.args[1]);
            emit(Code::Binary, e.op.span, dest, a, b).text = e.op.text;
        }
        break;
    }
    case Op::Conditional: {
        auto cond = value(e.args[0]);
        auto yes = block(), no = block(), merge = block();
        branch(cond, yes, no, e.op.span);
        current = yes;
        build(e.args[1], dest);
        jump(merge, loc);
        current = no;
        build(e.args[2], dest);
        jump(merge, loc);
        current = merge;
        break;
    }
    case Op::Array: {
        auto element = types[type(dest)].element;
        auto stride = types[element].size;
        for (size_t i = 0; i < e.args.size(); ++i) {
            auto part = subobject(dest, element, i * stride, span(e.args[i]));
            build(e.args[i], part);
        }
        break;
    }
    case Op::LogicalCopy: {
        auto source = place(e.args[0]);
        copy(dest, source, loc);
        break;
    }
    case Op::Take: {
        auto source = place(e.args[0]);
        bool advanced = types[h.type].advanced;
        auto exact = p.expr(e.args[0]).exact;
        auto table = save_table(source, loc, advanced && !exact);
        store(dest, source, loc, advanced, exact);
        if (advanced) {
            default_init(source, loc);
            if (table)
                emit(Code::RestoreTable, loc, source, table);
            activate(source, loc);
        }
        break;
    }
    case Op::Slice:
        slice(id, dest);
        break;
    case Op::SetActive: {
        auto slot = body.bindings.at(h.symbol);
        emit(Code::SetActive, loc, slot).bits = h.bits;
        break;
    }
    case Op::Assign:
        assign(id, dest);
        break;
    case Op::InitAt:
    case Op::DropAt:
    case Op::VolatileLoad:
    case Op::VolatileStore: {
        inspect_call(id);
        auto ptr = value(e.args[1]);
        auto target = indirect(ptr, loc);
        auto &t = types[type(target)];
        if (h.op == Op::InitAt) {
            build(e.args[2], target);
            emit(Code::Activate, loc, target);
        } else if (h.op == Op::DropAt) {
            auto &drop = emit(Code::Drop, loc, target);
            if (t.inheritable)
                drop.slot = t.drop_slot;
        } else {
            body.places[target].is_volatile = true;
            if (h.op == Op::VolatileLoad)
                store(dest, target, loc);
            else
                build(e.args[2], target);
        }
        break;
    }
    case Op::Construct:
        construct(id, dest);
        break;
    case Op::Call:
        call(id, dest);
        break;
    default:
        throw CompilerError("MIR", "invalid expression operation", loc);
    }
}

void Builder::assign(ExprId id, PlaceId result) {
    auto &e = tree.exprs[id];
    auto left = e.args[0], right = e.args[1];
    auto &lhs = p.expr(left);
    auto target = place(left, true);
    const auto &t = types[type(target)];
    auto site = e.op.span;
    bool whole = tracked(target) && lhs.op == Op::Variable;
    if (whole)
        emit(Code::BeginStore, site, target);
    auto table = save_table(target, site, !lhs.exact);
    if (t.advanced) {
        // Sections 4.10.8 and 6.3 disagree about a bare base conversion
        // used as a replacement. Carry its site to the flow check: an
        // inactive destination has no old value and no ordering conflict.
        auto conversion = [&](auto &&find, ExprId source) -> Span {
            if (p.expr(source).op == Op::Slice)
                return span(source);
            if (p.expr(source).op != Op::Conditional)
                return {};
            auto &args = tree.exprs[source].args;
            if (auto left = find(find, args[1]))
                return left;
            return find(find, args[2]);
        };
        auto &cleanup = emit(tracked(target) ? Code::DropIfActive : Code::Drop, site, target);
        cleanup.related = conversion(conversion, right);
        build(right, target);
    } else {
        // Basic assignment must snapshot the complete right side, including
        // aggregates that might alias the old destination, before the store.
        auto temp = temporary(type(target), site);
        if (e.op.text == "=")
            build(right, temp);
        else {
            if (whole)
                emit(Code::Use, span(left), target).text = "modify";
            auto original = temporary(type(target), site);
            store(original, target, site);
            auto rhs = value(right);
            emit(Code::Binary, site, temp, original, rhs).text =
                e.op.text.substr(0, e.op.text.size() - 1);
        }
        store(target, temp, site);
        if (result)
            store(result, temp, site);
    }
    if (table)
        emit(Code::RestoreTable, site, target, table);
    if (!whole) {
        if (auto root = access_root(left)) {
            auto &check = emit(Code::CheckOwner, site, body.bindings.at(root));
            check.text = std::string(sources.text(span(left)));
        }
    }
    if (tracked(target) || t.advanced)
        emit(Code::Activate, site, target);
}
} // namespace huc::mir

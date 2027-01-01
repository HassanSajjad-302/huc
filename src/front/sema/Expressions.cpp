#include "front/sema/Checker.h"
#include <algorithm>

namespace huc::front {
using syntax::Expr;

void Checker::check_old(ExprId id, Guarded context, ExprId enclosing, unsigned depth) {
    if (depth >= 384) {
        d.report(D::err_nesting_limit, where(id), {"expression", "384"});
        return;
    }
    if (d.stopped() || old_checked[id.index])
        return;
    old_checked[id.index] = true;
    auto &e = tree.exprs[id];
    if (e.kind == Expr::Old) {
        if (enclosing)
            d.report(D::err_old_nested, e.op.span)
                .note(D::note_source, tree.exprs[enclosing].op.span);
        if (context.span)
            d.report(D::err_guarded_old, e.op.span, {context.part, context.op})
                .note(D::note_guard, context.span, {context.op});
        enclosing = id;
    }
    for (size_t i = 0; i < e.args.size(); ++i) {
        auto guard = context;
        if (i && e.kind == Expr::Conditional)
            guard = {e.op.span, "?:", i == 1 ? "true arm" : "false arm"};
        if (i && e.short_circuit_binary())
            guard = {e.op.span, e.op.text, "right operand"};
        check_old(e.args[i], guard, enclosing, depth + 1);
    }
}

Diagnostic &Checker::type_error(D code, ExprId id, TypeId expected,
                                std::vector<std::string> values) {
    auto &failure = d.report(code, where(id), std::move(values));
    if (auto site = requirements[id.index]; site && expected)
        failure.note(D::note_required_type, site, {types[expected].name});
    return failure;
}

void Checker::convert(ExprId id, TypeId destination) {
    if (d.stopped() || !destination)
        return;
    auto &h = p.expr(id);
    auto source = h.type;
    if (source == destination || source == never_type)
        return;
    auto &s = types[source], &t = types[destination];
    if (types.rank(source, destination) >= 0) {
        h.convert_to = destination;
        return;
    }
    auto &e = tree.exprs[id];
    // A sign or an old marker does not change the kind of a literal.
    auto literal = [&] {
        auto *part = &e;
        while (part->kind == Expr::Old ||
               (part->kind == Expr::Unary && (part->op.text == "+" || part->op.text == "-")))
            part = &tree.exprs[part->args.front()];
        return part->kind == Expr::Literal || literal_only(id);
    };
    if (source == void_type)
        d.report(D::err_void_value, e.span, {text(id)});
    else if (s.numeric() && t.numeric() && s.kind != t.kind && literal())
        type_error(D::err_literal_kind, id, destination,
                   {s.kind == Kind::Integer ? "integer" : "floating", t.name});
    else if (s.pointer() && t.pointer())
        type_error(D::err_pointer_conversion, id, destination, {s.name, t.name});
    else if (s.callable() && t.callable()) {
        if (h.op == Op::Function && t.signature.calling == Convention::C)
            d.report(D::err_c_callback, e.span, {symbols[h.symbol].name, t.name})
                .note(D::note_declaration, symbols[h.symbol].span, {symbols[h.symbol].name});
        else if (h.op == Op::Function && t.slot() && symbols[h.symbol].slot < 0)
            d.report(D::err_virtual_slot, e.span,
                     {symbols[h.symbol].name, "only a virtual method supplies a slot"})
                .note(D::note_declaration, symbols[h.symbol].span, {symbols[h.symbol].name});
        else
            type_error(D::err_function_signature, id, destination, {s.name, t.name});
    } else if (types.derived(source, destination))
        d.report(D::err_base_conversion, e.span, {s.name, t.name});
    else
        type_error(D::err_type_mismatch, id, destination, {s.name, t.name});
}

void Checker::check_read(ExprId id) {
    auto &h = p.expr(id);
    if (h.place)
        h.transfer = Transfer::Read;
}
void Checker::check_move(ExprId id, bool base) {
    auto &h = p.expr(id);
    auto &t = types[h.type];
    if (t.abstract && !base)
        d.report(D::err_abstract_value, where(id), {t.name});
    if (h.op == Op::Take && t.advanced) {
        auto &source = p.expr(tree.exprs[id].args[0]);
        if (!source.writable)
            d.report(D::err_fixed_move, where(id), {text(tree.exprs[id].args[0])});
        if (!t.relocatable)
            d.report(D::err_nonrelocatable, where(id), {t.name});
        auto element = h.type;
        while (types[element].kind == Kind::Array)
            element = types[element].element;
        if (types[element].kind == Kind::Record && !types[element].foreign &&
            !p.default_init(element))
            explain_default(
                d.report(D::err_take_default, where(id), {text(tree.exprs[id].args[0]), t.name}),
                element);
    }
    if (h.op == Op::LogicalCopy && !t.copyable)
        d.report(D::err_copy_unavailable, where(id), {t.name});
    if (!h.place)
        return;
    if (!t.advanced) {
        h.transfer = Transfer::Copy;
        return;
    }
    if (!t.relocatable)
        d.report(D::err_nonrelocatable, where(id), {t.name});
    else if (!h.writable)
        d.report(D::err_fixed_move, where(id), {text(id)});
    h.transfer = Transfer::Relocate;
}

void Checker::consume(ExprId id, bool base) {
    auto &h = p.expr(id);
    if (h.type == never_type)
        return;
    h.transfer = h.op == Op::LogicalCopy ? Transfer::LogicalCopy
                 : h.op == Op::Take      ? Transfer::Take
                                         : Transfer::Direct;
    if (h.op == Op::LogicalCopy || h.op == Op::Take)
        return;
    check_move(id, base);
}
void Checker::transfer(ExprId id, TypeId dest, bool base) {
    expression(id, dest);
    convert(id, dest);
    consume(id, base);
}
SymbolId Program::direct_root(ExprId id) const {
    while (expr(id).op == Op::Field && !expr(id).arrow) {
        id = tree.exprs[id].args.front();
        if (types[expr(id).type].is_union)
            return {};
    }
    auto &h = expr(id);
    return h.op == Op::Variable && symbols[h.symbol].tracked() ? h.symbol : SymbolId{};
}

// A borrowed receiver owns no cleanup here, but its writable fields
// can be moved and restored within this method.
SymbolId Checker::lifetime_target(ExprId target, D error) {
    expression(target);
    if (d.stopped())
        return {};
    auto root = p.direct_root(target);
    auto &place = p.expr(target);
    if (root && place.writable && (place.op == Op::Field || !symbols[root].borrowed()))
        return root;
    auto &msg = d.report(error, where(target));
    if (auto sym = p.expr(target).symbol)
        msg.note(D::note_declaration, symbols[sym].span, {symbols[sym].name});
    return {};
}

void Checker::writable(ExprId id, std::string_view action) {
    auto &h = p.expr(id);
    if (!h.place)
        d.report(D::err_not_place, where(id), {std::string(action)});
    else if (!h.writable) {
        auto &message = d.report(D::err_read_only, where(id), {text(id), "read-only storage"});
        if (auto cause = read_only_cause(id); cause && symbols[cause].span)
            message.note(D::note_declaration, symbols[cause].span, {symbols[cause].name});
    }
}

// The fixed variable or field, or the pointer that only reads.
SymbolId Checker::read_only_cause(ExprId id) const {
    for (bool pointer = false; id;) {
        auto &h = p.expr(id);
        if (h.symbol && (pointer || !symbols[h.symbol].mut))
            return h.symbol;
        auto &args = tree.exprs[id].args;
        if (args.empty())
            break;
        pointer = h.arrow || h.op == Op::Deref;
        id = args[0];
        pointer |= h.op == Op::Index && types[p.expr(id).type].pointer();
    }
    return {};
}

// A qualified method names the original declaration, even when the
// exposed receiver type differs. The base subobject is at offset zero.
TypeId Checker::method_type(SymbolId id, TypeId qualifier, bool slot) {
    auto &method = symbols[id];
    if (!method.borrowed() || !qualifier)
        return method.type;
    auto sig = types[method.type].signature;
    sig.parameters.front() = types.pointer(qualifier, method.receiver == Receiver::MutBorrow);
    if (slot)
        sig.calling = Convention::Slot;
    return types.function(std::move(sig));
}

TypeId Checker::symbol(ExprId id, TypeId expected, bool callee) {
    auto &e = tree.exprs[id];
    auto &h = p.expr(id);
    if (e.path.parts.size() == 1 && intrinsic_name(e.op.text)) {
        d.report(D::err_intrinsic_name, e.span, {e.op.text, "a function value"});
        return error_type;
    }
    auto [sym, qualifier] = resolve_name(id);
    if (!sym)
        return error_type;
    h.symbol = sym;
    auto &s = symbols[sym];
    auto ty = s.type;
    auto &t = types[ty];
    record_type_use(e.span, ty);
    if (s.kind == SymbolKind::Constant) {
        h.op = Op::Value;
        h.constant = s.constant;
        h.bits = s.value;
    } else if (s.is_type()) {
        h.op = Op::TypeName;
        if (!callee)
            d.report(D::err_type_mismatch, e.span, {"type '" + s.name + "'", "a value"});
    } else if (s.kind == SymbolKind::Function) {
        h.op = Op::Function;
        h.constant = true;
        if (s.attrs.kernel)
            d.report(D::err_kernel_call, e.span, {s.name});
        if (t.signature.variadic && !callee)
            d.report(D::err_function_value, e.span, {s.name});
        if (qualifier && s.receiver != Receiver::None && !s.borrowed() && s.owner != qualifier) {
            d.report(D::err_function_value, e.span, {e.path.str()})
                .note(D::note_declaration, s.span, {s.name});
            return error_type;
        }
        if (s.slot >= 0) {
            if (callee) {
                // Type::method(p) dispatches just like p->method(). Only
                // p->Type::method() explicitly selects a particular body.
                h.dispatch = types[qualifier].inheritable;
            } else if (id != pointer_cast &&
                       (!types[expected].callable() || types[expected].slot())) {
                h.bits = static_cast<uint64_t>(s.slot) * 8 + 1;
                return method_type(sym, qualifier, true);
            }
            if (s.attrs.abstract && !h.dispatch)
                d.report(D::err_abstract_call, e.span, {s.name, types[qualifier].name})
                    .note(D::note_declaration, s.span, {s.name});
        }
        return method_type(sym, qualifier, false);
    } else {
        if (s.kind == SymbolKind::Field) {
            d.report(D::err_unknown_name, e.span, {e.path.str()});
            return error_type;
        }
        h.op = Op::Variable;
        h.place = true;
        h.writable = s.mut;
        h.volatile_ = s.volatile_;
        h.unaligned = s.under_aligned;
        h.exact = !s.borrowed() || !t.inheritable;
        if (s.tracked() && !s.borrowed())
            h.root = sym;
    }
    return ty;
}

TypeId Checker::member(ExprId id, bool callee) {
    auto &e = tree.exprs[id];
    auto &h = p.expr(id);
    auto base = e.args.front();
    auto t = expression(base);
    auto &obj = p.expr(base);
    h.arrow = e.op.text == "->";
    if (t == error_type)
        return t;
    if (h.arrow != types[t].pointer()) {
        d.report(D::err_member_access, e.op.span,
                 {h.arrow ? "." : "->", e.path.str(), types[t].name});
        return error_type;
    }
    bool can_write =
        h.arrow ? types[t].writable : obj.writable || (!obj.place && types[t].aggregate());
    auto actual = h.arrow ? types[t].element : t;
    if (types[actual].kind == Kind::Record &&
        !require_object(actual, e.span, "member access", true))
        return error_type;
    auto lookup_type = actual;
    auto &last = e.path.parts.back();
    bool exact = h.arrow ? !types[actual].inheritable : obj.exact;
    if (e.path.parts.size() > 1) {
        syntax::Path parent = e.path;
        parent.parts.pop_back();
        auto decl = lookup(parent);
        if (!decl)
            return error_type;
        if (!symbols[decl].is_type() || !types.derived(actual, symbols[decl].type)) {
            d.report(D::err_qualified_method, e.span, {parent.str()});
            return error_type;
        }
        lookup_type = symbols[decl].type;
        exact = true;
    }
    auto sym = p.member(lookup_type, last.text);
    if (!types[actual].foreign &&
        (last.text == "copy" || last.text == "drop" || last.text == "init")) {
        d.report(D::err_lifecycle_call, last.span, {last.text});
        return error_type;
    }
    if (!sym) {
        auto &msg =
            d.report(D::err_unknown_member, last.span, {types[lookup_type].name, last.text});
        if (auto decl = types[lookup_type].declaration; decl && symbols[decl].span)
            msg.note(D::note_declaration, symbols[decl].span, {types[lookup_type].name});
        if (types[lookup_type].foreign && c.macro(boundary, last.text))
            msg.note(D::note_c_macro, last.span, {last.text});
        return error_type;
    }
    auto &field = symbols[sym];
    refer(last.span, sym);
    h.symbol = sym;
    h.root = h.arrow ? SymbolId{} : obj.root;
    h.unaligned = !h.arrow && obj.unaligned;
    if (field.kind == SymbolKind::Constant) {
        d.report(D::err_unknown_member, last.span, {types[lookup_type].name, last.text})
            .explain("qualify the enumerator with its type");
        return error_type;
    }
    if (field.kind == SymbolKind::Function) {
        h.op = Op::Function;
        h.member_call = true;
        if (!callee || field.receiver == Receiver::None)
            d.report(D::err_function_value, e.span, {field.name});
        if (field.borrowed()) {
            if (field.receiver == Receiver::MutBorrow && !can_write)
                d.report(D::err_receiver, e.span, {field.name, "a writable object"})
                    .note(D::note_declaration, field.span, {field.name});
        } else {
            if (actual != field.owner)
                d.report(D::err_base_conversion, e.span,
                         {types[actual].name, types[field.owner].name});
            if (!h.arrow)
                consume(base);
            else if (types[actual].advanced && (!can_write || !types[actual].relocatable))
                d.report(!can_write ? D::err_fixed_move : D::err_nonrelocatable, e.span,
                         {!can_write ? text(base) : types[actual].name});
        }
        h.dispatch = field.slot >= 0 && !exact;
        if (field.attrs.abstract && !h.dispatch)
            d.report(D::err_abstract_call, last.span, {field.name, types[lookup_type].name});
    } else {
        if (e.path.parts.size() > 1)
            d.report(D::err_qualified_method, e.span, {e.path.str()});
        h.op = Op::Field;
        h.place = true;
        h.exact = true;
        h.writable = field.mut && can_write;
        h.volatile_ = field.volatile_ || (!h.arrow && obj.volatile_);
        h.bit_field = field.attrs.bits.has_value();
        if (h.bit_field && h.volatile_)
            d.report(D::err_c_type, e.span, {field.name, "volatile bit-field access"});
        h.unaligned |= field.under_aligned;
        if (field.type == error_type)
            d.report(D::err_c_type, e.span, {field.name, "field access"});
    }
    return field.type;
}

TypeId Checker::index(ExprId id) {
    auto &e = tree.exprs[id];
    auto &h = p.expr(id);
    auto base = expression(e.args[0]);
    auto idx = expression(e.args[1]);
    auto &t = types[base];
    auto &place = p.expr(e.args[0]);
    if (base == error_type || idx == error_type)
        return error_type;
    if ((!t.pointer() && t.kind != Kind::Array) || types[idx].kind != Kind::Integer) {
        d.report(D::err_array_index, e.span, {t.name, types[idx].name});
        return error_type;
    }
    h.op = Op::Index;
    h.place = true;
    h.writable = t.pointer() ? t.writable : place.writable;
    h.arrow = t.pointer();
    h.unaligned = !t.pointer() && place.unaligned;
    h.exact = !t.pointer() || !types[t.element].inheritable;
    if (!t.pointer())
        h.root = place.root;
    h.volatile_ = !t.pointer() && place.volatile_;
    return require_object(t.element, e.span, "indexing", true) ? t.element : error_type;
}

TypeId Checker::array_literal(ExprId id, TypeId expected) {
    auto &e = tree.exprs[id];
    auto &h = p.expr(id);
    h.op = Op::Array;
    h.exact = true;
    // A destination supplies context recursively. With no destination,
    // typed elements choose the common type before any literal is bound.
    if (!expected) {
        TypeId element;
        auto merge = [&](TypeId next) {
            if (!next || next == null_type || next == never_type || next == element)
                return;
            if (!element) {
                element = next;
                return;
            }
            auto common = types[element].numeric() && types[next].numeric()
                              ? types.common(element, next)
                              : error_type;
            if (common == error_type)
                d.report(D::err_common_type, e.span,
                         {types[element].name, types[next].name, "array elements"});
            element = common;
        };
        for (auto child : e.args)
            merge(tree.exprs[child].kind == Expr::Array ? expression(child) : hint(child));
        if (!element)
            element = default_type(e.args, UseDefault::Bind);
        if (!element) {
            for (auto child : e.args) {
                auto &node = tree.exprs[child];
                if (node.kind == Expr::Literal && node.op.text == "null")
                    continue;
                merge(expression(child));
            }
        }
        if (!element || !types[element].object()) {
            d.report(D::err_array_literal, e.span, {"array", "cannot infer a common element type"});
            return error_type;
        }
        expected = array_type(element, e.args.size(), e.span);
        if (expected == error_type)
            return error_type;
    }
    auto &t = types[expected];
    if (t.kind != Kind::Array || t.count != e.args.size()) {
        d.report(
            D::err_array_literal, e.span,
            {t.name, t.kind != Kind::Array ? "a non-array destination" : "wrong element count"});
        return error_type;
    }
    for (auto child : e.args) {
        requirements[child.index] = requirements[id.index];
        transfer(child, t.element);
    }
    return expected;
}

TypeId Checker::expression(ExprId id, TypeId expected, bool callee) {
    auto &e = tree.exprs[id];
    auto &h = p.expr(id);
    if (h.checked)
        return h.type;
    if (!old_checked[id.index])
        check_old(id, {}, {});
    if (d.stopped())
        return error_type;
    Depth depth(*this);
    h.checked = true;
    if (nesting > 384) {
        d.report(D::err_nesting_limit, e.span, {"expression", "384"});
        return error_type;
    }
    // An old marker used on its own still supplies a place, as in &(old 1).
    if (e.kind != Expr::Old && literal_only(id))
        return number(id, expected);
    if (d.stopped())
        return error_type;
    switch (e.kind) {
    case Expr::Symbol:
        h.type = symbol(id, expected, callee);
        break;
    case Expr::Literal:
        h.type = literal(id, expected);
        break;
    case Expr::Member:
        h.type = member(id, callee);
        break;
    case Expr::Index:
        h.type = index(id);
        break;
    case Expr::Call:
        h.type = call(id, expected);
        break;
    case Expr::Intrinsic:
        h.type = intrinsic(id, expected);
        break;
    case Expr::Array:
        h.type = array_literal(id, expected);
        break;
    case Expr::Unary:
        h.type = unary(id, expected);
        break;
    case Expr::Binary:
        h.type = binary(id, expected);
        break;
    case Expr::Assign:
        h.type = assignment(id);
        break;
    case Expr::Conditional:
        h.type = conditional(id, expected);
        break;
    case Expr::Active:
        d.report(D::err_active_form, e.span);
        break;
    case Expr::Old: {
        auto operand = e.args.front();
        requirements[operand.index] = requirements[id.index];
        h.type = expression(operand, expected);
        if (h.type == void_type || h.type == never_type)
            d.report(D::err_old_void, e.span, {text(operand)});
        consume(operand);
        h.op = Op::Old;
        h.writable = h.place = h.exact = true;
        break;
    }
    case Expr::Error:
        break;
    }
    check_projection(id);
    if (d.stopped())
        return h.type = error_type; // An error inside leaves no type.
    if (!h.place && types[h.type].aggregate())
        h.exact = true;
    return h.type;
}
} // namespace huc::front

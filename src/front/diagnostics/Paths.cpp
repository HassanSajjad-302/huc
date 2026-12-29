#include "front/diagnostics/Warnings.h"
#include <algorithm>

namespace huc::front::warning {
bool Path::contains(const Path &b) const {
    return bool(*this) && root == b.root && saved == b.saved && parts.size() <= b.parts.size() &&
           std::equal(parts.begin(), parts.end(), b.parts.begin());
}

std::string Analyzer::fingerprint(ExprId id) const {
    auto &e = tree.exprs[id];
    auto &h = p.expr(id);
    if (h.symbol && h.op == Op::Variable)
        return "v" + std::to_string(h.symbol.index);
    if (h.op == Op::Value)
        return "n" + std::to_string(h.bits);
    std::string key = e.op.text;
    if (h.symbol)
        key += std::to_string(h.symbol.index);
    for (auto child : e.args)
        key += "(" + fingerprint(child) + ")";
    return key;
}

ExprId Analyzer::fixed(ExprId id) const {
    auto &h = p.expr(id);
    if (h.op != Op::Variable || !h.symbol)
        return {};
    auto &sym = p.symbols[h.symbol];
    if (sym.mut || !sym.definition || sym.kind == SymbolKind::Parameter)
        return {};
    return p.definition(h.symbol).value;
}
Path Analyzer::path(ExprId id, unsigned depth) const {
    if (!id || depth > 192)
        return {};
    auto &h = p.expr(id);
    auto &e = tree.exprs[id];
    if (h.op == Op::Variable)
        return {h.symbol};
    if (h.op == Op::Old)
        return {{}, id};
    if (h.op == Op::Deref)
        return pointee(e.args[0], depth + 1);
    if (h.op == Op::Field || h.op == Op::Index || (h.member_call && h.op == Op::Function)) {
        auto base = e.args[0];
        auto result = h.arrow ? pointee(base, depth + 1) : path(base, depth + 1);
        if (h.op == Op::Field) {
            if (p.types[p.symbols[h.symbol].owner].native_union())
                result.parts.push_back("union");
            result.parts.push_back("." + std::to_string(h.symbol.index));
        }
        if (h.op == Op::Index)
            result.parts.push_back("[" + fingerprint(e.args[1]) + "]");
        return result;
    }
    return {};
}
Path Analyzer::pointee(ExprId id, unsigned depth) const {
    if (!id || depth > 192)
        return {};
    auto &e = tree.exprs[id];
    auto &h = p.expr(id);
    if (h.op == Op::Address)
        return path(e.args[0], depth + 1);
    if (h.op == Op::Old || h.op == Op::Cast)
        return pointee(e.args[0], depth + 1);
    if (auto init = fixed(id))
        return pointee(init, depth + 1);
    auto result = path(id, depth + 1);
    result.parts.push_back("*");
    result.indirect = true;
    return result;
}
// A missing origin means an ordinary number. An exact copy keeps its
// source. Offsetting, tagging or masking an address gives a new origin:
// the lifetime still matters, but the original byte offset need not hold.
ExprId Analyzer::address_origin(ExprId id) const {
    auto &h = p.expr(id);
    auto &e = tree.exprs[id];
    auto &args = e.args;
    auto &op = e.op.text;
    if (auto init = fixed(id))
        return origin(init);
    if (h.op == Op::Conditional) {
        auto left = origin(args[1]), right = origin(args[2]);
        if (!flow.finishes(args[1]))
            return right;
        if (!flow.finishes(args[2]) || left == right)
            return left;
        return left || right ? id : ExprId{};
    }
    if (h.op == Op::Old || (h.op == Op::Unary && op == "+"))
        return origin(args[0]);
    if (h.op == Op::Cast || h.op == Op::BitCast) {
        auto arg = args[0];
        // Keep casts that may recover an enclosing object. The byte
        // check needs the target type even after a fixed copy.
        if (type(id).pointer() && p.types[type(id).element].aggregate() && origin(arg))
            return id;
        if (!type(id).pointer() || type(arg).pointer() || p.expr(arg).type == null_type ||
            origin(arg))
            return origin(arg);
        // An opaque integer can be made into a pointer. Zero is still null.
        auto n = number(arg);
        return n && n->is_zero() ? ExprId{} : id;
    }
    if (type(id).pointer())
        return h.op == Op::Value && !h.bits ? ExprId{} : id;
    if (h.op != Op::Binary)
        return {};
    auto left = origin(args[0]), right = origin(args[1]);
    if (left && right && (op == "&" || op == "|")) {
        if (left == right)
            return left;
        // Repeated syntax can suggest an escape without proving that the
        // two evaluations produced exactly the same byte address.
        return fingerprint(left) == fingerprint(right) ? id : ExprId{};
    }
    if (op == "&" && (left || right)) {
        auto mask = left ? args[1] : args[0];
        if (auto init = fixed(mask))
            mask = init;
        auto n = number(mask);
        const bool keeps = n ? n->low_bits() >> 32 != 0 : tree.exprs[mask].op.text == "~";
        return keeps ? id : ExprId{};
    }
    if (op == "-")
        return left && !right ? id : ExprId{};
    if (op == "+" || op == "|" || op == "^")
        return bool(left) != bool(right) ? id : ExprId{};
    return {};
}

void Analyzer::find_addresses() {
    origins.resize(p.exprs.size());
    const auto width = p.types[usize_type].size;
    p.each_checked_expression([&](ExprId id) {
        auto &t = type(id);
        if (flow.finishes(id) && (t.pointer() || (t.kind == Kind::Integer && t.size >= width)))
            origins[id.index] = address_origin(id);
    });
}

// Collect the addresses that a value carries, itself or in a part. An array
// literal and a fieldwise init keep each input as a part.
void Analyzer::addresses(ExprId value, std::vector<Access> &out) const {
    std::vector<ExprId> work{value};
    std::set<ExprId> visited; // Several arms can share a fixed binding.
    while (!work.empty()) {
        auto id = work.back();
        work.pop_back();
        if (!flow.finishes(id))
            continue;
        if (auto source = origin(id))
            id = source;
        else if (!type(id).aggregate())
            continue;
        if (!visited.insert(id).second)
            continue;
        auto &h = p.expr(id);
        auto parts = tree.exprs[id].args;
        if (h.op == Op::Address) {
            out.emplace_back(path(parts[0]), parts[0]);
            continue;
        }
        if (h.op == Op::Conditional ||
            (h.op == Op::Construct && p.symbols[h.symbol].attrs.fieldwise))
            parts.erase(parts.begin()); // The condition or the type.
        else if (h.op != Op::Cast && h.op != Op::BitCast && h.op != Op::Old && h.op != Op::Unary &&
                 h.op != Op::Binary && h.op != Op::Array)
            parts = {fixed(id)};
        work.insert(work.end(), parts.rbegin(), parts.rend());
    }
}

std::optional<Integer> Analyzer::number(ExprId id) const {
    auto value = constant::Evaluator(p, d, sources).value(id);
    if (!value.known() || value.data.symbolic())
        return {};
    auto &t = p.types[value.data.type];
    if (t.kind != Kind::Integer)
        return {};
    return Integer::from_bits(value.data.bits, 8 * t.size, t.is_signed);
}

namespace {
// Exact numbers. A huge offset cannot wrap back into the region.
void advance(Bytes &region, const Integer &n, uint64_t size, std::string_view op = "+") {
    region.offset = region.offset.apply(op, n.apply("*", Integer::from_bits(size, 64, false)));
}
} // namespace
std::optional<Bytes> Analyzer::bytes(ExprId id, unsigned depth) const {
    id = origin(id);
    if (!id || depth > 192)
        return {};
    auto &h = p.expr(id);
    auto &e = tree.exprs[id];
    if (h.op == Op::Cast) {
        auto region = bytes(e.args[0], depth + 1);
        if (!region || !region->field)
            return region;
        // Only integer arithmetic can move back from a later field.
        // A fixed copy of a pointer keeps the byte array's limits.
        if (!region->offset.is_zero() && type(origin(e.args[0])).pointer())
            return region;
        constant::Evaluator evaluator(p, d, sources);
        if (evaluator.recovers_object(region->field, region->offset, type(id).element))
            return {};
        return region;
    }
    if (h.op == Op::Binary && (e.op.text == "+" || e.op.text == "-")) {
        auto base = e.args[0], index = e.args[1];
        if (!origin(base))
            std::swap(base, index);
        auto region = bytes(base, depth + 1);
        auto n = number(index);
        if (!region || !n)
            return {};
        const bool pointer = type(base).pointer();
        advance(*region, *n, pointer ? p.types[type(base).element].size : 1, e.op.text);
        if (!pointer) // Integer arithmetic wraps.
            region->offset = Integer::from_bits(region->offset.low_bits(), 64, true);
        return region;
    }
    if (h.op != Op::Address)
        return {};
    auto ref = e.args[0];
    Integer offset("0");
    if (p.expr(ref).op == Op::Index) {
        auto &sub = tree.exprs[ref];
        auto n = number(sub.args[1]);
        if (!n)
            return {};
        ref = sub.args[0];
        if (type(ref).pointer()) {
            auto base = bytes(ref, depth + 1);
            if (base)
                advance(*base, *n, p.types[type(ref).element].size);
            return base;
        }
        offset = *n;
    }
    auto &t = type(ref);
    if (!t.count || (t.element != builtin(Builtin::U8) && t.element != char_type))
        return {};
    auto sym = p.expr(ref).symbol;
    return Bytes{sym ? p.symbols[sym].span : site(ref),
                 text(ref),
                 t.size,
                 sym ? p.symbols[sym].alignment : t.align,
                 offset,
                 p.expr(ref).op == Op::Field ? ref : ExprId{}};
}

bool Analyzer::check_bytes(ExprId pointer, TypeId access, Span span, ExprId index) {
    auto region = bytes(pointer);
    if (!region)
        return false;
    auto &t = p.types[access];
    if (index) {
        auto n = number(index);
        if (!n)
            return false;
        advance(*region, *n, t.size);
    }
    auto &r = *region;
    auto offset = r.offset.str();
    auto at = r.offset.low_bits();
    auto remaining = !r.offset.fits(64, false) || at > r.size ? 0 : r.size - at;
    const bool short_slot = remaining < t.size;
    const bool misaligned = at % std::min<uint64_t>(r.alignment, t.align) != 0;
    if (!(short_slot || misaligned) || !seen.emplace(D::warn_byte_slot, span).second)
        return false;
    auto &msg = d.report(D::warn_byte_slot, span, {t.name, offset, r.name});
    msg.note(D::note_storage, r.origin,
             {r.name, std::to_string(r.size), std::to_string(r.alignment)});
    if (short_slot)
        msg.note(D::note_capacity, site(pointer),
                 {std::to_string(t.size), std::to_string(remaining)});
    if (misaligned)
        msg.note(D::note_alignment, site(pointer), {offset, std::to_string(t.align)});
    return true;
}
bool Analyzer::owned(const Path &place) const {
    return !place.root || (p.symbols[place.root].tracked() && !p.symbols[place.root].borrowed());
}
// An init publishes an address by storing it outside its own locals.
void Analyzer::check_store(const Path &to, ExprId value) {
    if (fn && p.definition(fn).kind == syntax::Decl::Constructor && (to.indirect || !owned(to)))
        check_escape(value, false);
}
void Analyzer::check_escape(ExprId id, bool result) {
    std::vector<Access> paths;
    addresses(id, paths);
    for (auto &[place, root] : paths) {
        if (!place || place.indirect)
            continue;
        if (result) {
            if (!owned(place))
                continue;
            if (seen.emplace(D::warn_return_local_address, site(root)).second)
                d.report(D::warn_return_local_address, site(root), {text(root)})
                    .note(D::note_return, site(id), {text(root)});
        } else if (place.root && p.symbols[place.root].borrowed() && fn) {
            auto &owner = p.types[p.symbols[fn].owner];
            if (!owner.relocatable)
                continue;
            if (seen.emplace(D::warn_self_address, site(root)).second)
                d.report(D::warn_self_address, site(root), {text(root), owner.name})
                    .note(D::note_declaration, p.symbols[owner.declaration].span, {owner.name});
        }
    }
}
} // namespace huc::front::warning

#include "front/diagnostics/Warnings.h"
#include <algorithm>
#include <limits>

namespace huc::front::warning {
bool Path::contains(const Path &b) const {
    return bool(*this) && root == b.root && saved == b.saved && parts.size() <= b.parts.size() &&
           std::equal(parts.begin(), parts.end(), b.parts.begin());
}

// Different members diverge immediately after a shared union boundary.
// Starting one ends the entire other member, independent of their sizes.
// Following a pointer in the destination starts a different object.
bool Path::replaces(const Path &read) const {
    if (contains(read))
        return true;
    if (!*this || root != read.root || saved != read.saved)
        return false;
    auto [a, b] = std::mismatch(parts.begin(), parts.end(), read.parts.begin(), read.parts.end());
    return a != parts.begin() && a != parts.end() && b != read.parts.end() &&
           *std::prev(a) == "union" && std::find(a, parts.end(), "*") == parts.end();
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
void Analyzer::addresses(ExprId id, std::vector<Access> &out, unsigned depth) const {
    if (!id || depth > 192)
        return;
    auto &h = p.expr(id);
    auto &e = tree.exprs[id];
    if (h.op == Op::Address) {
        out.emplace_back(path(e.args[0]), e.args[0]);
        return;
    }
    if (h.op == Op::Cast || h.op == Op::Old)
        addresses(e.args[0], out, depth + 1);
    else if (h.op == Op::Conditional) {
        addresses(e.args[1], out, depth + 1);
        addresses(e.args[2], out, depth + 1);
    } else if (h.op == Op::Binary && (type(id).pointer() || type(id).kind == Kind::Integer)) {
        for (auto arg : e.args)
            addresses(arg, out, depth + 1);
    } else if (auto init = fixed(id))
        addresses(init, out, depth + 1);
}

std::optional<int64_t> Analyzer::number(ExprId id) const {
    auto &h = p.expr(id);
    auto &t = type(id);
    if (h.op != Op::Value && h.op != Op::Layout)
        return {};
    if (t.kind != Kind::Integer && t.kind != Kind::Bool)
        return {};
    if (!t.is_signed && h.bits > INT64_MAX)
        return {};
    return static_cast<int64_t>(h.bits);
}
namespace {
bool advance(Bytes &region, int64_t delta, uint64_t scale) {
    int64_t change;
    return !__builtin_mul_overflow(delta, static_cast<int64_t>(scale), &change) &&
           !__builtin_add_overflow(region.offset, change, &region.offset);
}
} // namespace
std::optional<Bytes> Analyzer::bytes(ExprId id, unsigned depth) const {
    if (!id || depth > 192)
        return {};
    auto &h = p.expr(id);
    auto &e = tree.exprs[id];
    if (auto v = fixed(id))
        return bytes(v, depth + 1);
    if (h.op == Op::Old || h.op == Op::Cast)
        return bytes(e.args[0], depth + 1);
    if (h.op == Op::Binary && (e.op.text == "+" || e.op.text == "-")) {
        auto base = e.args[0], index = e.args[1];
        if (!type(base).pointer() && type(index).pointer())
            std::swap(base, index);
        auto region = bytes(base, depth + 1);
        auto n = number(index);
        if (!region || !n)
            return {};
        uint64_t stride = type(base).pointer() ? p.types[type(base).element].size : 1;
        if (e.op.text == "-" && *n == std::numeric_limits<int64_t>::min())
            return {};
        if (!advance(*region, e.op.text == "-" ? -*n : *n, stride))
            return {};
        return region;
    }
    if (h.op != Op::Address)
        return {};
    auto ref = e.args[0];
    int64_t offset = 0;
    if (p.expr(ref).op == Op::Index) {
        auto &sub = tree.exprs[ref];
        auto n = number(sub.args[1]);
        if (!n)
            return {};
        ref = sub.args[0];
        if (type(ref).pointer()) {
            auto base = bytes(ref, depth + 1);
            if (!base || !advance(*base, *n, p.types[type(ref).element].size))
                return {};
            return base;
        }
        offset = *n;
    }
    auto &t = type(ref);
    if (t.kind != Kind::Array || (t.element != builtin(Builtin::U8) && t.element != char_type))
        return {};
    auto sym = p.expr(ref).symbol;
    return Bytes{sym ? p.symbols[sym].span : site(ref), text(ref), t.size,
                 sym ? p.symbols[sym].alignment : t.align, offset};
}

void Analyzer::check_bytes(ExprId pointer, TypeId access, Span span, ExprId index) {
    auto region = bytes(pointer);
    if (!region)
        return;
    auto &t = p.types[access];
    if (index) {
        auto n = number(index);
        if (!n || !advance(*region, *n, t.size))
            return;
    }
    auto &r = *region;
    auto offset = std::to_string(r.offset);
    auto remaining = r.offset < 0 || uint64_t(r.offset) > r.size ? 0 : r.size - r.offset;
    const bool short_slot = remaining < t.size;
    const bool misaligned =
        (r.offset % static_cast<int64_t>(std::min<uint64_t>(r.alignment, t.align))) != 0;
    if (!(short_slot || misaligned) || !seen.emplace(D::warn_byte_slot, span).second)
        return;
    auto &msg = d.report(D::warn_byte_slot, span, {t.name, offset, r.name});
    msg.note(D::note_storage, r.origin,
             {r.name, std::to_string(r.size), std::to_string(r.alignment)});
    if (short_slot)
        msg.note(D::note_capacity, site(pointer),
                 {std::to_string(t.size), std::to_string(remaining)});
    if (misaligned)
        msg.note(D::note_alignment, site(pointer), {offset, std::to_string(t.align)});
}
void Analyzer::check_escape(ExprId id, bool result) {
    if (!type(id).pointer() && p.expr(id).type != usize_type)
        return;
    std::vector<Access> paths;
    addresses(id, paths);
    for (auto &[place, root] : paths) {
        if (!place || place.indirect)
            continue;
        if (result) {
            if (place.root &&
                (!p.symbols[place.root].tracked() || p.symbols[place.root].borrowed()))
                continue;
            if (seen.emplace(D::warn_return_local_address, site(root)).second)
                d.report(D::warn_return_local_address, site(root), {text(root)})
                    .note(D::note_return, site(id), {text(root)});
        } else if (place.root && p.symbols[place.root].borrowed() && fn) {
            auto &owner = p.types[p.symbols[fn].owner];
            if (!owner.relocatable)
                continue;
            publishes.insert(owner.declaration);
            if (seen.emplace(D::warn_self_address, site(root)).second)
                d.report(D::warn_self_address, site(root), {text(root), owner.name})
                    .note(D::note_declaration, p.symbols[owner.declaration].span, {owner.name});
        }
    }
}
} // namespace huc::front::warning

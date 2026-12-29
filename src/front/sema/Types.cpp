#include "huc/front/Program.h"
#include <algorithm>
#include <sstream>

namespace huc::front {
Types::Types() {
    auto add = [&](Kind kind, std::string name, unsigned bytes = 0, bool sign = false) {
        auto key = data_.add({kind, name, bytes, bytes ? bytes : 1, 0, sign});
        builtins_.emplace(name, key);
    };
    add(Kind::Invalid, "<error>");
    add(Kind::Void, "void");
    add(Kind::Never, "never");
    add(Kind::Null, "null");
    add(Kind::Bool, "bool", 1);
    add(Kind::Integer, "c8", 1, true);
    for (bool sign : {true, false})
        for (auto bytes : {1, 2, 4, 8})
            add(Kind::Integer, (sign ? "i" : "u") + std::to_string(bytes * 8), bytes, sign);
    add(Kind::Float, "f32", 4);
    add(Kind::Float, "f64", 8);
    builtins_.emplace("isize", isize_type);
    builtins_.emplace("usize", usize_type);
}

TypeId Types::named(std::string_view name) const {
    auto it = builtins_.find(name);
    return it == builtins_.end() ? TypeId{} : it->second;
}
TypeId Types::integer(unsigned size, bool sign) const {
    if (size != 1 && size != 2 && size != 4 && size != 8)
        return error_type;
    return named((sign ? "i" : "u") + std::to_string(8 * size));
}
TypeId Types::pointer(TypeId to, bool writable) {
    auto [it, added] = pointers_.try_emplace({to, writable});
    if (added) {
        auto &elem = (*this)[to];
        bool parens = elem.callable() || elem.writable;
        auto name = parens ? "(" + elem.name + ")" : elem.name;
        Type t{Kind::Pointer, (writable ? "mut " : "") + name + "*", 8, 8};
        t.writable = writable;
        t.element = to;
        it->second = data_.add(std::move(t));
    }
    return it->second;
}
TypeId Types::array(TypeId e, uint64_t n) {
    auto [it, added] = arrays_.try_emplace({e, n});
    if (added) {
        auto &elem = (*this)[e];
        std::string name = elem.callable() ? "(" + elem.name + ")" : elem.name;
        Type t{Kind::Array, name + "[" + std::to_string(n) + "]"};
        t.element = e;
        t.count = n;
        t.complete = false;
        it->second = data_.add(std::move(t));
    }
    return it->second;
}
TypeId Types::function(Signature sig) {
    auto [it, added] = functions_.try_emplace(sig);
    if (added) {
        std::string name = "fn";
        if (sig.calling == Convention::C)
            name += " [callconv(c)]";
        if (sig.calling == Convention::Slot)
            name += " [virtual]";
        name += "(";
        for (size_t i = 0; i < sig.parameters.size(); ++i) {
            if (i)
                name += ", ";
            name += (*this)[sig.parameters[i]].name;
        }
        if (sig.variadic)
            name += ", ...";
        name += ") -> " + (*this)[sig.result].name;
        unsigned size = sig.calling == Convention::Slot ? 4 : 8;
        Type t{Kind::Function, std::move(name), size, size};
        t.signature = std::move(sig);
        it->second = data_.add(std::move(t));
    }
    return it->second;
}
TypeId Types::record(std::string name, SymbolId symbol) {
    Type t{Kind::Record, std::move(name)};
    t.complete = false;
    t.declaration = symbol;
    return data_.add(std::move(t));
}
TypeId Types::enumeration(std::string name, SymbolId declaration, TypeId repr) {
    auto &r = (*this)[repr];
    Type t{Kind::Enum, std::move(name), r.size, r.align};
    t.element = repr;
    t.declaration = declaration;
    t.is_signed = r.is_signed;
    t.complete = false;
    return data_.add(std::move(t));
}
bool Types::bit_castable(TypeId id) const {
    while ((*this)[id].kind == Kind::Array)
        id = (*this)[id].element;
    return (*this)[id].numeric();
}
int Types::distance(TypeId type, TypeId base) const {
    int steps = 0;
    for (auto t = type; t; t = (*this)[t].base, ++steps)
        if (t == base)
            return steps;
    return -1;
}
int Types::rank(TypeId a, TypeId b) const {
    if (a == b || a == never_type)
        return 0;
    auto &from = (*this)[a];
    auto &to = (*this)[b];
    if (a == null_type && (to.pointer() || to.callable()))
        return 0;
    if (from.kind == Kind::Integer && to.kind == Kind::Integer) {
        if (from.is_signed == to.is_signed && from.size <= to.size)
            return 1;
        if (!from.is_signed && to.is_signed && from.size < to.size)
            return 1;
    }
    if (from.kind == Kind::Float && to.kind == Kind::Float && from.size <= to.size)
        return 1;
    if (from.pointer() && to.pointer() && (!to.writable || from.writable)) {
        // Fewer steps up to a base are better, and then keeping `mut`.
        auto steps = distance(from.element, to.element);
        if (steps >= 0)
            return 1 + 2 * steps + (from.writable && !to.writable);
    }
    return -1;
}
TypeId Types::common(TypeId a, TypeId b) {
    if (a == b || b == never_type)
        return a;
    if (a == never_type)
        return b;
    auto &l = (*this)[a];
    auto &r = (*this)[b];
    // `c8` and the byte type of the same sign convert both ways. Choose the
    // byte, so that the order of the operands does not matter.
    if (rank(b, a) >= 0 && !(a == char_type && r.size == l.size))
        return a;
    if (rank(a, b) >= 0)
        return b;
    // Both sides may need a conversion: a derived pointer converts up
    // while its writable base counterpart drops write permission. Only
    // the immediate pointee can participate, never an inner pointer.
    if (l.pointer() && r.pointer()) {
        if (derived(l.element, r.element))
            return pointer(r.element, false);
        if (derived(r.element, l.element))
            return pointer(l.element, false);
    }
    if (l.kind == Kind::Integer && r.kind == Kind::Integer) {
        auto bytes = std::max(l.size * (l.is_signed ? 1 : 2), r.size * (r.is_signed ? 1 : 2));
        return integer(bytes, true);
    }
    return error_type;
}
void Program::allocate_hir() {
    exprs.resize(tree.exprs.size());
    statements.resize(tree.statements.size());
    bindings.resize(tree.decls.size());
    type_refs.resize(tree.types.size());
}
SymbolId Program::member(TypeId type, std::string_view name) const {
    for (TypeId t = type; t; t = types[t].base) {
        auto &fields = types[t].members;
        if (auto it = fields.find(name); it != fields.end())
            return it->second;
    }
    return {};
}
SymbolId Program::default_init(TypeId type) const {
    for (auto init : types[type].constructors)
        if (types[symbols[init].type].signature.parameters.size() == 1)
            return init;
    return {};
}
const syntax::Decl &Program::definition(SymbolId id) const {
    auto &s = symbols[id];
    return tree.decls[s.definition ? s.definition : s.declaration];
}
std::string Program::dump_hir() const {
    std::ostringstream text;
    unsigned i = 0;
    for (auto &sym : symbols)
        text << "d" << i++ << " " << sym.qualified << " : " << types[sym.type].name << '\n';
    constexpr const char *kinds[] = {
        "invalid",        "value",  "string",     "fn",      "variable", "field",
        "index",          "deref",  "address",    "unary",   "binary",   "conditional",
        "assign",         "cast",   "slice",      "array",   "call",     "construct",
        "logical_copy",   "take",   "old",        "init_at", "drop_at",  "volatile_load",
        "volatile_store", "active", "set_active", "layout",  "bit_as",   "type"};
    constexpr const char *uses[] = {"observe", "read",         "copy", "relocate",
                                    "direct",  "logical_copy", "take", "discard"};
    i = 0;
    for (auto &e : exprs) {
        text << "e" << i++ << " " << kinds[static_cast<int>(e.op)] << " : " << types[e.type].name
             << " " << uses[static_cast<int>(e.transfer)];
        if (e.symbol)
            text << " d" << e.symbol.index;
        if (e.convert_to)
            text << " -> " << types[e.convert_to].name;
        text << '\n';
    }
    return text.str();
}
} // namespace huc::front

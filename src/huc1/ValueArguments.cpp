#include "huc1/Workspace.h"

namespace huc::stage {
// Eligibility depends on every declared part. Equality depends only on
// stored values. A padding byte, a lifetime flag or an inactive union
// member must never change the specialization that is selected.
bool Session::value_argument(Binding &b, const std::string &name, Span request_site) {
    if (b.storage)
        b.value = b.storage->value;
    b.storage.reset();
    b.object = 0;
    b.writable = false;
    b.temporary = false;
    auto reject = [&](std::string reason) {
        diag.report(D::err_binder, b.site ? b.site : request_site, {name, std::move(reason)});
        return false;
    };
    if (!b.identity)
        return !b.type.ends_with("*") || b.type.starts_with("fn(") ||
               reject("a data pointer has no specialization key");
    auto &p = workspace->program;
    auto eligible = [&](auto &self, front::TypeId id) -> bool {
        auto &type = p.types[id];
        if (type.advanced || type.pointer() || type.dynamic)
            return reject("value must be Basic and contain no data pointer");
        if (type.kind == front::Kind::Array)
            return self(self, type.element);
        if (type.kind == front::Kind::Record) {
            if (type.is_union && type.foreign)
                return reject("a C union has no tracked live member");
            if (type.base && !self(self, type.base))
                return false;
            for (auto field : type.fields)
                if (!self(self, p.symbols[field].type))
                    return false;
        }
        return true;
    };
    if (!eligible(eligible, b.identity))
        return false;
    if (!p.types[b.identity].aggregate())
        return true;
    auto &v = b.value;
    std::string key = type_name(p, b.identity) + "{";
    auto add = [&](auto &self, front::TypeId id, uint64_t offset, unsigned width = 0) -> bool {
        poll(request.cancellation);
        auto &type = p.types[id];
        if (type.kind == front::Kind::Array) {
            auto stride = 8 * p.types[type.element].size;
            for (uint64_t i = 0; i < type.count; ++i)
                if (!self(self, type.element, offset + i * stride))
                    return false;
        } else if (type.native_union()) {
            auto member = v.members.find({offset / 8, id});
            if (member == v.members.end()) {
                key += "empty;";
                return true;
            }
            auto &field = p.symbols[member->second];
            key += field.name + "=";
            return self(self, field.type, offset);
        } else if (type.kind == front::Kind::Record) {
            if (type.base && !self(self, type.base, offset))
                return false;
            for (auto member : type.fields) {
                auto &field = p.symbols[member];
                if (field.name != "_" && !self(self, field.type, offset + field.bit_offset,
                                               field.attrs.bits.value_or(0)))
                    return false;
            }
        } else {
            auto bits = v.field(offset, width ? width : type.size * 8, false);
            if (!bits)
                return reject("an unwritten part has no specialization key");
            if (auto ref = v.pointers.find(offset / 8); ref != v.pointers.end()) {
                if (!type.callable() || ref->second.kind != interp::Pointer::Kind::Function)
                    return reject("a data pointer has no specialization key");
                auto target = ref->second.function;
                if (target && p.symbols[target].foreign)
                    key += workspace->foreign_identity(p.symbols[target].foreign);
                else
                    key += ref->second.text;
            } else
                key += std::to_string(*bits);
            key += ";";
        }
        return true;
    };
    if (!add(add, b.identity, 0))
        return false;
    b.value_key = std::move(key) + "}";
    return true;
}
} // namespace huc::stage

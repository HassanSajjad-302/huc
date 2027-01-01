#include "huc1/Workspace.h"
#include <algorithm>

namespace huc::stage {
// Copy just the target facts needed to display a value. The graph stops
// at pointers, so it is finite even for a recursive type. All children
// share one snapshot of the parent object.
struct ValueLayout {
    struct Member {
        std::string name;
        Span site;
        uint64_t offset;
        bool writable;
        std::shared_ptr<const ValueLayout> layout;
        unsigned first_bit = 0, width = 0;
        front::SymbolId symbol;
    };
    front::TypeId id;
    bool record = false, native_union = false;
    front::Type type;
    std::vector<Member> fields;
    std::shared_ptr<const ValueLayout> element;
    std::map<uint64_t, std::string> enumerators;
};

std::shared_ptr<const ValueLayout> Session::layout(front::TypeId id) {
    if (auto it = layouts.find(id); it != layouts.end())
        return it->second;
    auto &p = workspace->program;
    auto &type = p.types[id];
    auto result = std::make_shared<ValueLayout>();
    result->id = id;
    result->native_union = type.native_union();
    result->record = type.kind == front::Kind::Record && !type.foreign && !type.is_union;
    auto &out = result->type;
    out.kind = type.kind;
    out.name = state.present(type_name(p, id));
    out.size = type.size;
    out.is_signed = type.is_signed;
    out.count = type.count;
    if (type.kind == front::Kind::Array)
        result->element = layout(type.element);
    if (type.kind == front::Kind::Enum)
        for (auto &[bits, symbol] : type.enumerators)
            result->enumerators.emplace(bits, out.name + "::" + p.symbols[symbol].name);
    if (type.kind == front::Kind::Record) {
        if (type.base)
            result->fields.push_back({"base", {}, 0, true, layout(type.base)});
        for (auto field : type.fields) {
            auto &s = p.symbols[field];
            if (s.name != "_")
                result->fields.push_back({s.name, workspace->location(s.span).source,
                                          s.bit_offset / 8, s.mut, layout(s.type),
                                          static_cast<unsigned>(s.bit_offset % 8),
                                          s.attrs.bits.value_or(0), field});
        }
    }
    if (type.complete)
        layouts[id] = result;
    return result;
}

struct Contents {
    interp::Value value;
    std::map<uint64_t, std::string> pointers;
    explicit Contents(const interp::Value &v) : value(v) {
        for (auto &[offset, ptr] : value.pointers) {
            auto &text = pointers[offset];
            if (ptr.kind == interp::Pointer::Kind::String)
                text = quote(ptr.text);
            else if (ptr.kind == interp::Pointer::Kind::Function)
                text = qualifier(ptr.text);
            else if (ptr.handover && !ptr.handover->empty())
                text = "<handed over>";
            else if (auto object = ptr.object.lock(); object && object->live)
                text = object->allocation ? "allocation " + std::to_string(object->allocation)
                                          : "<compiler object>";
            else
                text = "<expired>";
            if (ptr.offset)
                text += "+" + std::to_string(ptr.offset);
        }
        value.pointers.clear();
    }
};
} // namespace huc::stage

namespace huc {
struct CompilerVariable::Data {
    std::shared_ptr<const stage::Contents> contents;
    std::shared_ptr<const stage::ValueLayout> layout;
    uint64_t offset = 0;
    void describe(CompilerVariable &out) const {
        auto &type = layout->type;
        auto &v = contents->value;
        out.type = type.name;
        if (offset > v.bytes.size() || type.size > v.bytes.size() - offset) {
            out.kind = Kind::Inactive;
            out.value = "<unavailable>";
            return;
        }
        if (layout->record) {
            auto status = v.records.find({offset, layout->id});
            if (status == v.records.end() || status->second != interp::Lifetime::Live) {
                out.kind = Kind::Inactive;
                out.value = status == v.records.end() ? "<unbuilt>" : "<inactive>";
                return;
            }
        }
        if (type.aggregate()) {
            out.child_count = layout->element ? type.count : layout->fields.size();
            out.value = type.name + " {" + std::to_string(type.size) + " bytes}";
            out.data = std::make_shared<Data>(*this);
            return;
        }
        if (!std::all_of(v.written.begin() + offset, v.written.begin() + offset + type.size,
                         [](uint8_t mask) { return mask == 0xff; })) {
            out.kind = Kind::Inactive;
            out.value = "<unwritten>";
            return;
        }
        if (type.slot()) {
            uint64_t raw = 0;
            for (unsigned i = 0; i < type.size; ++i)
                raw |= uint64_t(v.bytes[offset + i]) << (8 * i);
            out.value = raw ? "<virtual slot " + std::to_string((raw - 1) / 8) + ">" : "null";
            return;
        }
        if (type.pointer() || type.callable()) {
            auto found = contents->pointers.find(offset);
            out.value = found == contents->pointers.end() ? "null" : found->second;
            return;
        }
        uint64_t bits = 0;
        for (uint64_t i = 0; i < std::min<uint64_t>(type.size, 8); ++i)
            bits |= uint64_t(v.bytes[offset + i]) << (8 * i);
        out.bits = bits;
        if (auto found = layout->enumerators.find(bits); found != layout->enumerators.end())
            out.value = found->second;
        else if (type.name == "c8")
            out.value = stage::quote(std::string(1, static_cast<char>(bits)), '\'');
        else
            out.value = interp::Value::number(bits, type.size).display(type);
    }
};

std::optional<CompilerVariable> CompilerVariable::child(uint64_t index) const {
    if (!data || index >= child_count)
        return {};
    CompilerVariable result;
    auto view = *data;
    if (auto &element = data->layout->element) {
        result.name = "[" + std::to_string(index) + "]";
        result.writable = writable;
        result.declaration = declaration;
        view.offset += element->type.size * index;
        view.layout = element;
    } else {
        auto &field = data->layout->fields.at(index);
        result.name = field.name;
        result.declaration = field.site;
        result.writable = writable && field.writable;
        if (data->layout->native_union) {
            auto &members = view.contents->value.members;
            auto it = members.find({view.offset, data->layout->id});
            if (it == members.end() || it->second != field.symbol) {
                result.type = field.layout->type.name;
                result.kind = Kind::Inactive;
                result.value = "<inactive>";
                return result;
            }
        }
        view.offset += field.offset;
        view.layout = field.layout;
        if (field.width) {
            auto &t = field.layout->type;
            result.type = t.name;
            auto bits = view.contents->value.field(view.offset * 8 + field.first_bit, field.width,
                                                   t.is_signed);
            if (bits) {
                auto v = interp::Value::number(*bits, t.size);
                result.bits = v.bits();
                result.value = v.display(t);
            } else {
                result.kind = Kind::Inactive;
                result.value = "<unwritten>";
            }
            return result;
        }
    }
    view.describe(result);
    return result;
}
} // namespace huc

namespace huc::stage {
CompilerVariable Session::inspect(const Binding &binding, std::string name) {
    using Kind = CompilerVariable::Kind;
    using Form = Binding::Form;
    if (name.empty())
        name = binding.name;
    CompilerVariable out{std::move(name), binding.type,     {},
                         binding.site,    binding.writable, binding.id};
    out.object = binding.object;
    out.type = state.present(std::move(out.type));
    switch (binding.form) {
    case Form::Value: {
        auto &v = binding.storage ? binding.storage->value : binding.value;
        if (binding.storage && !binding.storage->live) {
            out.kind = Kind::Inactive;
            out.value = "<inactive>";
        } else if (binding.identity) {
            auto t = layout(binding.identity);
            if (t->type.name == "meta::Code" || t->type.name == "meta::Name") {
                out.kind = t->type.name == "meta::Code" ? Kind::Code : Kind::Name;
                if (v.bits() && v.bits() <= handles.size()) {
                    auto &saved = *handles[v.bits() - 1];
                    out.value = out.kind == Kind::Name ? spelling(saved.tokens) : "<fragment>";
                } else
                    out.value = "<unwritten>";
            } else
                CompilerVariable::Data{std::make_shared<Contents>(v), t}.describe(out);
        } else
            out.value = value_text(binding);
        return out;
    }
    case Form::Family:
    case Form::Type:
        out.kind = Kind::Type;
        out.value = state.present(binding.type);
        return out;
    case Form::Capture:
        out.kind = Kind::Expression;
        break;
    case Form::Name:
        out.kind = Kind::Name;
        break;
    case Form::Code:
        out.kind = Kind::Code;
        break;
    case Form::Block:
        out.kind = Kind::Block;
        out.value = "<caller block>";
        return out;
    case Form::List:
        out.kind = Kind::List;
        out.value = std::to_string(binding.entries.size()) + " entries";
        return out;
    case Form::Parameter:
        out.kind = Kind::Expression;
        break;
    }
    out.value = spelling(binding.tokens);
    return out;
}
CompilerVariable Session::inspect(front::SymbolId id, const interp::Value &v) {
    auto &p = workspace->program;
    auto &s = p.symbols[id];
    Binding b;
    b.identity = s.type;
    b.name = s.name;
    b.type = type_name(p, s.type);
    b.writable = s.mut;
    b.site = workspace->location(s.span).source;
    b.value = v;
    if (auto it = execution_symbols.find(id); it != execution_symbols.end())
        b.id = it->second;
    return inspect(b);
}

std::vector<Bound> Session::visible_values(const Context &ctx) const {
    std::vector<Bound> result;
    if (request.observe)
        for (auto &[name, b] : ctx.locals)
            if (b->binder || b->parameter)
                result.push_back(b);
    return result;
}
} // namespace huc::stage

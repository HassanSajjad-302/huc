#include "huc1/Environment.h"

namespace huc::stage {
const interp::Value &Binding::read() const {
    if (auto v = std::get_if<interp::Value>(&data))
        return *v;
    return std::get<Storage>(data)->value;
}
Binding::Storage Binding::storage() const {
    auto object = std::get_if<Storage>(&data);
    return object ? *object : nullptr;
}
Binding::Storage Binding::ensure_storage() {
    if (auto v = std::get_if<interp::Value>(&data))
        data =
            std::make_shared<interp::Object>(interp::Object{std::move(*v), writable, true, site});
    return std::get<Storage>(data);
}
void Binding::freeze() {
    if (auto object = storage())
        data = object->value;
}

LocalScope::LocalScope(const Bindings &bindings) {
    for (auto &[name, b] : bindings)
        bind(name, b);
}
LocalScope::Layer &LocalScope::edit() {
    if (!current)
        current = std::make_shared<Layer>();
    else if (current.use_count() != 1)
        current = std::make_shared<Layer>(*current);
    return *current;
}
void LocalScope::enter(Kind kind) {
    auto inner = std::make_shared<Layer>();
    inner->kind = kind;
    inner->outer = std::move(current);
    current = std::move(inner);
}
// A compiler loop introduces scopes for its counters and its per-round
// bindings, but no braces around its output. Pass only program declarations
// on to the enclosing scope. A saved body keeps its own original layer.
void LocalScope::publish_runtime(LocalScope &outer) && {
    auto level = std::move(current);
    if (!level)
        return;
    if (level.use_count() == 1)
        level->outer.reset();
    for (auto &[name, entry] : level->names)
        if (!std::holds_alternative<Bound>(entry.declaration))
            outer.edit().names.insert_or_assign(name, entry);
}

const LocalScope::Entry *LocalScope::find(std::string_view name) const {
    for (const Layer *layer = current.get(); layer; layer = layer->outer.get())
        if (auto it = layer->names.find(name); it != layer->names.end())
            return &it->second;
    return nullptr;
}
bool LocalScope::declared_here(std::string_view name, bool compiler) const {
    // A compiler loop has its own counter and round bindings. Its output
    // belongs to the first enclosing program scope, even in nested loops.
    for (const Layer *layer = current.get(); layer; layer = layer->outer.get()) {
        if (layer->names.contains(name))
            return true;
        if (compiler || layer->kind == Kind::Block)
            break;
    }
    return false;
}
Bound LocalScope::binding(std::string_view name) const {
    if (auto e = find(name))
        if (auto b = std::get_if<Bound>(&e->declaration))
            return *b;
    return {};
}
const Local *LocalScope::runtime(std::string_view name) const {
    auto e = find(name);
    return e ? std::get_if<Local>(&e->declaration) : nullptr;
}
const std::string *LocalScope::family(std::string_view name) const {
    auto e = find(name);
    return e ? std::get_if<std::string>(&e->declaration) : nullptr;
}
std::optional<bool> LocalScope::permission(std::string_view name) const {
    if (auto e = find(name))
        return e->permission;
    return {};
}
void LocalScope::bind(const std::string &name, Bound b) {
    edit().names[name].declaration = std::move(b);
}
void LocalScope::declare(const std::string &name, Local local) {
    edit().names[name].declaration = std::move(local);
}
void LocalScope::parameter(const std::string &name, std::string type, Span site, bool mut) {
    auto &entry = edit().names[name];
    if (type.ends_with("*"))
        entry.permission = type.starts_with("mut ");
    entry.declaration = Local{std::move(type), {}, site, mut, true};
}
void LocalScope::family(const std::string &name, std::string key) {
    edit().names[name].declaration = std::move(key);
}
void LocalScope::permission(const std::string &name, bool writable) {
    edit().names[name].permission = writable;
}
std::span<const Bound> LocalScope::owned() const {
    if (!current)
        return {};
    return current->owned;
}

Bindings LocalScope::bindings() const {
    Bindings result;
    for (const Layer *layer = current.get(); layer; layer = layer->outer.get())
        for (auto &[name, e] : layer->names)
            if (auto b = std::get_if<Bound>(&e.declaration); b && *b && find(name) == &e)
                result.emplace(name, *b);
    return result;
}
std::map<std::string, bool, std::less<>> LocalScope::permissions() const {
    std::map<std::string, bool, std::less<>> result;
    for (const Layer *layer = current.get(); layer; layer = layer->outer.get())
        for (auto &[name, e] : layer->names)
            if (e.permission && find(name) == &e)
                result.emplace(name, *e.permission);
    return result;
}
} // namespace huc::stage

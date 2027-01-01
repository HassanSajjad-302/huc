#include "huc1/Workspace.h"
#include "llvm/ADT/ScopeExit.h"
#include <algorithm>

namespace huc::stage {
// A specialization can name an object its caller did not import. The
// defining file's completed state supplies missing objects for reads only.
// Rebind pointers to existing entries first, including inactive ones.
Bound Session::fallback(Module &m, const Token &name) {
    auto key = m.name + "::" + name.text;
    if (!m.saved.contains(key)) {
        diag.report(D::err_state_unavailable, name.site, {key})
            .note(D::note_declaration, m.compiler_names.at(name.text), {name.text});
        return {};
    }
    auto [it, inserted] = borrowed.try_emplace(m.id);
    auto &view = it->second;
    if (inserted) {
        using Object = std::shared_ptr<interp::Object>;
        std::map<const interp::Object *, Object> targets;
        auto borrow = [&](const Object &prior, const std::string &label, Object existing) {
            if (!prior)
                return Object{};
            if (existing) {
                targets[prior.get()] = existing;
                return existing;
            }
            auto copy = std::make_shared<interp::Object>(*prior);
            copy->read_only_origin = label;
            targets[prior.get()] = copy;
            return copy;
        };
        for (auto &[id, original] : m.allocations)
            view.heap[id] = borrow(original, m.name, heap.contains(id) ? heap.at(id) : Object{});
        for (auto &[path, original] : m.saved) {
            auto entry = std::make_shared<Binding>(*original);
            entry->storage = borrow(original->storage, path,
                                    globals.contains(path) ? globals.at(path)->storage : Object{});
            view.bindings[path] = std::move(entry);
        }
        for (auto &[source, copy] : targets) {
            if (copy->read_only_origin.empty())
                continue;
            for (auto &[offset, pointer] : copy->value.pointers) {
                auto object = pointer.object.lock();
                if (object && targets.contains(object.get()))
                    pointer.object = targets.at(object.get());
            }
        }
    }
    return view.bindings.at(key);
}

void Session::cleanup(ModuleId module, std::vector<Bound> &locals, size_t from) {
    while (!diag.stopped() && locals.size() > from) {
        auto b = std::move(locals.back());
        locals.pop_back();
        roots.erase(b->object);
        if (!b->storage || !b->storage->live)
            continue;
        if (b->identity && workspace->program.types[b->identity].advanced) {
            // The final owner can destroy an immutable object. Use its
            // original storage so self references and dispatch still work.
            b->storage->writable = true;
            Context scope{module};
            scope.locals.emplace("__huc_object", b);
            Token site{"", b->site};
            Tokens call{generated(site, "drop_at", Kind::Builtin), generated(site, "("),
                        generated(site, "&"), generated(site, "__huc_object", Kind::Name),
                        generated(site, ")")};
            evaluate(call, scope, {}, true);
        }
        b->storage->live = false;
        std::erase_if(compiler_storage, [&](auto &entry) { return entry.second == b; });
    }
}

// A late program definition starts with its own defining module's
// completed view. Compiler activations deliberately inherit the caller.
void Session::in_definition(ModuleId module, const std::function<void()> &prepare) {
    if (current == module) {
        prepare();
        return;
    }
    auto &m = inputs.modules[module];
    auto prior = std::move(globals);
    auto memory = std::move(heap);
    auto size = allocated;
    auto ports = compiler_storage;
    auto saved_borrows = std::move(borrowed);
    borrowed.clear();
    auto parent = state_owner;
    state_owner = module;
    auto restore = llvm::scope_exit([&] {
        globals = std::move(prior);
        heap = std::move(memory);
        allocated = size;
        compiler_storage = std::move(ports);
        borrowed = std::move(saved_borrows);
        state_owner = parent;
    });
    globals.clear();
    heap.clear();
    merge(m.saved, m.allocations);
    prepare();
    if (!diag.stopped() && (!globals.empty() || !heap.empty()))
        cleanup_state(m);
}

void Session::cleanup_state(Module &m) {
    Evaluation scope(*this);
    std::vector<Bound> values;
    for (auto &[name, b] : globals)
        if (b->form == Binding::Form::Value)
            values.push_back(b);
    std::sort(values.begin(), values.end(), [](auto &l, auto &r) { return l->id < r->id; });
    auto parent = state_owner;
    state_owner = m.id;
    enter(CompilerFrame::Kind::Module, m.name, m.header.front().site);
    cleanup(m.id, values);
    if (!diag.stopped())
        check_heap(m.header.front().site, nullptr, true);
    leave(m.header.front().site);
    state_owner = parent;
}

void Session::cleanup_modules() {
    auto prior = std::move(globals);
    auto memory = std::move(heap);
    Evaluation scope(*this);
    for (auto it = inputs.order.rbegin(); it != inputs.order.rend() && !diag.stopped(); ++it) {
        auto &m = inputs.modules[*it];
        if (m.saved.empty() && m.allocations.empty())
            continue;
        globals.clear();
        heap.clear();
        borrowed.clear();
        merge(m.saved, m.allocations);
        cleanup_state(m);
    }
    globals = std::move(prior);
    heap = std::move(memory);
}
void Session::check_heap(Span boundary, const interp::Value *held, bool complete) {
    if (heap.empty())
        return;
    std::set<const interp::Object *> reachable;
    std::vector<const interp::Value *> work;
    if (!complete) {
        if (held)
            work.push_back(held);
        auto root = [&](const Bound &b) {
            if (b->storage && b->storage->live)
                work.push_back(&b->storage->value);
            else if (!b->storage)
                work.push_back(&b->value);
        };
        for (auto &[n, b] : globals)
            root(b);
        for (auto &[id, ref] : roots)
            if (auto b = ref.lock())
                root(b);
    }
    while (!work.empty()) {
        auto value = work.back();
        work.pop_back();
        for (auto &[offset, ptr] : value->pointers) {
            auto target = ptr.object.lock();
            if (target && target->live && reachable.insert(target.get()).second)
                work.push_back(&target->value);
        }
    }
    for (auto &[id, obj] : heap)
        if (obj->live && !reachable.contains(obj.get())) {
            auto t = workspace->spelling(obj->element);
            auto n = std::to_string(obj->count);
            diag.report(D::err_eval_leak, boundary,
                        {n, t, complete ? "module cleanup" : "end of evaluation"})
                .note(D::note_allocation, obj->site, {n, t});
            return;
        }
}
} // namespace huc::stage

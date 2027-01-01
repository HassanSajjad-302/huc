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
            if (auto prior = original->storage())
                entry->data = borrow(
                    prior, path, globals.contains(path) ? globals.at(path)->storage() : Object{});
            view.bindings[path] = std::move(entry);
        }
        for (auto &[source, copy] : targets) {
            if (copy->read_only_origin.empty())
                continue;
            for (auto &[offset, pointer] : copy->value.pointers) {
                auto object = pointer->object.lock();
                if (object && targets.contains(object.get()))
                    pointer = pointer->to(targets.at(object.get()));
            }
        }
    }
    return view.bindings.at(key);
}

void Session::cleanup(ModuleId module, std::span<const Bound> locals) {
    for (auto it = locals.rbegin(); !diag.stopped() && it != locals.rend(); ++it) {
        auto b = *it;
        roots.erase(b->object);
        auto storage = b->storage();
        if (!storage || !storage->live)
            continue;
        if (b->identity && workspace->program.types[b->identity].advanced) {
            // The final owner can destroy an immutable object. Use its
            // original storage so self references and dispatch still work.
            storage->writable = true;
            Context scope{module};
            scope.names.bind("__huc_object", b);
            Token site{"", b->site};
            Tokens call{generated(site, "drop_at", Kind::Builtin), generated(site, "("),
                        generated(site, "&"), generated(site, "__huc_object", Kind::Name),
                        generated(site, ")")};
            evaluate(call, scope, {}, true);
        }
        storage->live = false;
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

// Live objects behind the pointers of some values.
static std::set<const interp::Object *> reach(std::vector<const interp::Value *> work) {
    std::set<const interp::Object *> found;
    while (!work.empty()) {
        auto value = work.back();
        work.pop_back();
        for (auto &[offset, ptr] : value->pointers) {
            auto target = ptr->object.lock();
            if (target && target->live && found.insert(target.get()).second)
                work.push_back(&target->value);
        }
    }
    return found;
}

// A later import replaces whole objects. Storage that only the earlier version owned
// goes with it. Another object can still point there, so keep that part, but do not
// expect anybody to release it.
void Session::discard(std::span<const std::shared_ptr<interp::Object>> replaced) {
    if (heap.empty() || replaced.empty())
        return;
    std::vector<const interp::Value *> before, now;
    for (auto &obj : replaced)
        before.push_back(&obj->value);
    auto behind = reach(std::move(before));
    std::erase_if(behind, [&](const interp::Object *obj) {
        auto entry = heap.find(obj->allocation);
        return entry == heap.end() || entry->second.get() != obj;
    });
    if (behind.empty())
        return;
    for (auto &[key, b] : globals)
        now.push_back(&b->read());
    auto needed = reach(std::move(now));
    for (auto obj : behind) {
        if (needed.contains(obj))
            heap.at(obj->allocation)->discarded = true;
        else
            heap.erase(obj->allocation);
    }
}

void Session::check_heap(Span boundary, const interp::Value *held, bool complete) {
    if (heap.empty())
        return;
    std::vector<const interp::Value *> work;
    if (!complete) {
        if (held)
            work.push_back(held);
        auto root = [&](const Bound &b) {
            if (auto storage = b->storage(); !storage || storage->live)
                work.push_back(&b->read());
        };
        for (auto &[n, b] : globals)
            root(b);
        for (auto &[id, ref] : roots)
            if (auto b = ref.lock())
                root(b);
    }
    auto reachable = reach(std::move(work));
    for (auto &[id, obj] : heap)
        if (obj->live && !obj->discarded && !reachable.contains(obj.get())) {
            auto t = workspace->spelling(obj->element);
            auto n = std::to_string(obj->count);
            diag.report(D::err_eval_leak, boundary,
                        {n, t, complete ? "module cleanup" : "end of evaluation"})
                .note(D::note_allocation, obj->site, {n, t});
            return;
        }
    // Released storage stays in the state, so that an import cannot bring it back to life.
    // No import knows what began in this module.
    std::erase_if(heap,
                  [&](auto &entry) { return !entry.second->live && entry.first > inherited; });
}
} // namespace huc::stage

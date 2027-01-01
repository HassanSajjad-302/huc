#include "huc1/Workspace.h"

namespace huc::stage {
namespace {
// Find the postfix operand ending at the member operator. Balanced
// operands stay intact when a call, index or previous member is chained.
View receiver(View v) {
    auto i = v.size();
    while (i) {
        auto &last = v[--i];
        if (last == ")" || last == "]") {
            auto open = last == ")" ? "(" : "[";
            unsigned depth = 1;
            while (i && depth) {
                auto &t = v[--i];
                if (t == last.text)
                    ++depth;
                if (t == open)
                    --depth;
            }
            if (i &&
                (last == "]" || v[i - 1].kind == Kind::Name || v[i - 1] == ")" || v[i - 1] == "]"))
                continue;
        }
        if (!i || !(v[i - 1] == "." || v[i - 1] == "->" || v[i - 1] == "::"))
            break;
        --i;
    }
    return v.subspan(i);
}
} // namespace

size_t Session::method(View v, Context &ctx, Tokens &out) {
    if (out.size() < 2)
        return 0;
    bool pointer = out.back() == "->";
    auto object = receiver(View(out).first(out.size() - 1));
    if (object.empty())
        return 0;
    auto &p = workspace->program;
    front::TypeId id;
    if (out.back() == "::") {
        workspace->sync();
        auto name = compact(object);
        auto last = name.rfind("::");
        if (last == name.npos)
            name = inputs.modules[ctx.module].name + "::" + name;
        else
            for (size_t i = 0; i + 1 < last;)
                if (name[i] == ':' && name[i + 1] == ':') {
                    name.replace(i, 2, ".");
                    --last;
                } else
                    ++i;
        auto found = p.registry.find(name);
        if (found == p.registry.end() || !p.symbols[found->second].is_type())
            return 0;
        id = p.symbols[found->second].type;
    } else {
        id = infer(object, ctx);
    }
    if (!id || diag.stopped())
        return 0;
    auto &t = p.types[id];
    auto local = ctx.names.runtime(object.front().text);
    bool writable = pointer ? t.writable : local && local->writable;
    if (pointer && t.pointer())
        id = t.element;
    while (id && p.types[id].declaration) {
        prepare_record(id, v.front().site);
        if (diag.stopped())
            return 0;
        auto &s = p.symbols[p.types[id].declaration];
        auto path = s.qualified;
        auto key = path + "::" + v.front().text;
        if (groups.contains(key)) {
            auto ns = path.substr(0, path.rfind("::"));
            if (!inputs.names.contains(ns))
                return 0;
            Reference ref{inputs.names.at(ns), 0, key, writable};
            return resolve(v, ctx, out, nullptr, &ref);
        }
        id = p.types[id].base;
    }
    return 0;
}
} // namespace huc::stage

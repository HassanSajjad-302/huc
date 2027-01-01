#include "huc1/Workspace.h"
#include <algorithm>

namespace huc::stage {
using interp::Pointer;
using interp::Value;

// An intrinsic has a checked private signature. Only a call instruction
// reaching its symbol can invoke it. No compiler operation has a C address.
std::string Session::builtin(ModuleId module, const Token &site, std::vector<std::string> params,
                             std::string result, interp::Intrinsic body) {
    auto name = "__huc_intrinsic_" + std::to_string(operations.size());
    std::string signature = "fn " + name + "(";
    for (size_t i = 0; i < params.size(); ++i) {
        if (i)
            signature += ", ";
        signature += "arg" + std::to_string(i) + ": " + params[i];
    }
    signature += ") -> " + result + ";";
    Tokens decl{generated(site, signature)};
    auto id = workspace->compiler(module, decl, true);
    if (!id || diag.stopped())
        return {};
    operations.emplace(id, std::move(body));
    display_names[name] = "meta::" + site.text;
    return name;
}

std::optional<std::string> Session::view_bytes(const Value &view, Span where,
                                               Diagnostics &errors) const {
    // The compiler's view is the first and length fields of Slice<c8>.
    // Respect the declared length, including any embedded zeros.
    if (view.bytes.size() != 16 || !view.initialized()) {
        errors.report(D::err_text_argument, where);
        return {};
    }
    uint64_t size = 0;
    for (size_t i = 0; i < 8; ++i)
        size |= uint64_t(view.bytes[8 + i]) << (8 * i);
    auto ptr = view.address();
    if (!size)
        return std::string{};
    if (ptr.kind == Pointer::Kind::String) {
        if (ptr.offset <= ptr.text.size() && size <= ptr.text.size() - ptr.offset)
            return ptr.text.substr(ptr.offset, size);
    } else {
        auto obj = ptr.object.lock();
        if (!obj || !obj->live) {
            errors.report(D::err_eval_dangling, where, {"read"});
            return {};
        }
        auto &v = obj->value;
        auto end = std::min<uint64_t>(v.bytes.size(), ptr.end);
        if (ptr.offset >= ptr.begin && ptr.offset <= end && size <= end - ptr.offset) {
            for (size_t i = ptr.offset; i < ptr.offset + size; ++i)
                if (v.written[i] != 0xff) {
                    errors.report(D::err_eval_unwritten, where, {"string data"});
                    return {};
                }
            return std::string(v.bytes.begin() + ptr.offset, v.bytes.begin() + ptr.offset + size);
        }
    }
    errors.report(D::err_eval_bounds, where, {"read", std::to_string(size), "string view"});
    return {};
}

size_t Session::operation(View v, Context &ctx, Tokens &out) {
    auto &op = v[2];
    if (!ctx.compiler_body && !ctx.evaluating) {
        diag.report(D::err_phase_escape, op.site, {"meta::" + op.text});
        return 3;
    }
    size_t i = 3;
    std::string target;
    if (at(v, i, "<")) {
        auto end = matching(v, i);
        if (end == v.size()) {
            expected(op.site, "'>'");
            return 3;
        }
        target = type(v.subspan(i + 1, end - i - 1), ctx);
        i = end + 1;
    }
    if (diag.stopped())
        return i;
    if (!at(v, i, "(") || matching(v, i) == v.size()) {
        expected(op.site, "a complete argument list");
        return i;
    }
    auto last = matching(v, i);
    auto args = v.subspan(i + 1, last - i - 1);
    auto slots = expressions(args, ctx);
    auto key = std::to_string(ctx.module.index) + "/" + op.text + "/" + target;
    std::string name;
    if (op == "error") {
        if (slots.size() != 1 || !target.empty()) {
            diag.report(D::err_text_argument, op.site);
            return last + 1;
        }
        bool literal = args.size() == 1 && args.front().kind == Kind::String;
        key += literal ? "/literal" : "/view";
        if (!intrinsic_names.contains(key)) {
            if (!literal && !inputs.names.contains("std")) {
                diag.report(D::err_text_argument, op.site);
                return last + 1;
            }
            if (!literal)
                demand({inputs.names.at("std"), 0, "std::StringView"}, ctx, op.site);
            intrinsic_names[key] =
                builtin(ctx.module, op, {literal ? "c8*" : "std::StringView"}, "never",
                        [this, literal](auto values, Span site, Diagnostics &d) {
                            auto bytes = literal ? std::optional(values[0].address().text)
                                                 : view_bytes(values[0], site, d);
                            if (bytes)
                                d.report(D::err_user, site, {*bytes});
                            return Value{};
                        });
        }
        name = intrinsic_names[key];
    } else {
        bool allocate = op == "allocate";
        if (target.empty() || slots.size() != (allocate ? 1u : 2u)) {
            diag.report(
                D::err_phase_arguments, op.site,
                {"meta::" + op.text, "expected an element type and " +
                                         std::string(allocate ? "one operand" : "two operands")});
            return last + 1;
        }
        auto id = workspace->resolve(ctx.module, target, op.site);
        if (!id || diag.stopped())
            return last + 1;
        auto &t = workspace->program.types[id];
        if (!t.complete || !t.object() || !t.size) {
            diag.report(D::err_incomplete_type, op.site, {op.text, target});
            return last + 1;
        }
        auto pointer = "mut " + (t.writable || t.callable() ? "(" + target + ")" : target) + "*";
        if (!intrinsic_names.contains(key)) {
            if (allocate)
                intrinsic_names[key] =
                    builtin(ctx.module, op, {"usize"}, pointer,
                            [this, id](auto values, Span site, Diagnostics &d) {
                                auto n = values[0].bits(), size = workspace->program.types[id].size;
                                auto limit = request.limits.storage_bytes;
                                if (allocated > limit || n > (limit - allocated) / size) {
                                    d.report(D::err_eval_limit, site,
                                             {"storage byte", std::to_string(limit)});
                                    return Value{};
                                }
                                auto object = std::make_shared<interp::Object>();
                                object->site = workspace->location(site).source;
                                object->allocation = ++next_allocation;
                                object->element = id;
                                object->count = n;
                                object->value = Value(n * size);
                                heap.emplace(object->allocation, object);
                                allocated += n * size;
                                return Value::pointer(
                                    Pointer{Pointer::Kind::Object, object, 0, {}, 0, n * size, id});
                            });
            else
                intrinsic_names[key] = builtin(
                    ctx.module, op, {pointer, "usize"}, "void",
                    [this, id](auto values, Span site, Diagnostics &d) {
                        auto ptr = values[0].address();
                        auto object = ptr.object.lock();
                        if (object && !object->read_only_origin.empty()) {
                            d.report(D::err_state_read_only, site,
                                     {"deallocate", object->read_only_origin});
                        } else if (!object || !object->allocation || !object->live || ptr.offset ||
                                   object->element != id || object->count != values[1].bits()) {
                            auto &error =
                                d.report(D::err_eval_deallocate, site, {workspace->spelling(id)});
                            if (object && object->allocation)
                                error.note(D::note_allocation, object->site,
                                           {std::to_string(object->count),
                                            workspace->spelling(object->element)});
                        } else if (auto payload = std::find_if(
                                       object->value.records.begin(), object->value.records.end(),
                                       [&](auto &e) {
                                           return e.second == interp::Lifetime::Live &&
                                                  workspace->program.types[e.first.type].advanced;
                                       });
                                   payload != object->value.records.end()) {
                            auto n = payload->first.offset / workspace->program.types[id].size;
                            d.report(D::err_eval_live_slot, site, {std::to_string(n)})
                                .note(D::note_allocation, object->site,
                                      {std::to_string(object->count), workspace->spelling(id)});
                        } else {
                            object->live = false;
                            allocated -= object->value.bytes.size();
                            object->value = {};
                        }
                        return Value{};
                    });
        }
        name = intrinsic_names[key];
    }
    if (!diag.stopped()) {
        auto call = generated(op, name, Kind::Name);
        if (!call.origin)
            call.origin = ctx.origin;
        out.push_back(std::move(call));
        out.push_back(v[i]);
        rewrite(args, ctx, out);
        out.push_back(v[last]);
    }
    return last + 1;
}
} // namespace huc::stage

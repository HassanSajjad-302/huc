#include "front/diagnostics/Warnings.h"
#include <algorithm>

namespace huc::front::warning {

void Analyzer::check_alias(ExprId value, const Path &target, const std::string &name) {
    auto &h = p.expr(value);
    auto &e = tree.exprs[value];
    if (!flow.runs(value))
        return;
    if (h.op == Op::Conditional) {
        check_alias(e.args[1], target, name);
        check_alias(e.args[2], target, name);
        return;
    }
    if (h.op == Op::Call && !flow.interrupted(value) && type(value).aggregate() &&
        type(value).relocatable) {
        std::vector<Access> paths;
        if (h.member_call) {
            auto head = e.args.front();
            if (p.symbols[h.symbol].borrowed())
                paths.emplace_back(path(head), tree.exprs[head].args[0]);
        }
        for (size_t i = 1; i < e.args.size(); ++i)
            addresses(e.args[i], paths);
        for (auto &[input, expr] : paths) {
            if (!target.contains(input))
                continue;
            if (seen.emplace(D::warn_result_alias, site(expr)).second)
                d.report(D::warn_result_alias, site(expr), {text(e.args.front()), name})
                    .note(D::note_result, e.span, {name});
            break;
        }
    } else if (h.op == Op::Array) {
        for (size_t i = 0; i < e.args.size(); ++i) {
            auto part = target;
            part.parts.push_back("[n" + std::to_string(i) + "]");
            check_alias(e.args[i], part, name + "[" + std::to_string(i) + "]");
        }
    } else if (h.op == Op::Construct && p.symbols[h.symbol].attrs.fieldwise) {
        auto &f = p.symbols[h.symbol];
        for (size_t i = 1; i < e.args.size(); ++i) {
            auto part = target;
            auto &field = p.symbols[f.params[i]].name;
            auto member = type(value).members.at(field);
            part.parts.push_back("." + std::to_string(member.index));
            check_alias(e.args[i], part, name + "." + field);
        }
    }
}

void Analyzer::check_replace(ExprId id) {
    auto &e = tree.exprs[id];
    bool init = p.expr(id).op == Op::InitAt;
    auto left = e.args[init ? 1 : 0], right = e.args.back();
    if (!flow.finishes(left) || (!init && !type(left).advanced))
        return;
    auto dest = init ? pointee(left) : path(left);
    if (!dest)
        return;
    auto name = init ? "*" + text(left) : text(left);
    if (init && p.expr(left).op == Op::Address)
        name = text(tree.exprs[left].args[0]);
    check_alias(right, dest, name);
}
} // namespace huc::front::warning

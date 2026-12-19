#include "front/diagnostics/Warnings.h"
#include <algorithm>

namespace huc::front::warning {

void Analyzer::check_alias(ExprId value, const Path &target, const std::string &name) {
    auto &h = p.expr(value);
    auto &e = tree.exprs[value];
    if (h.op == Op::Conditional) {
        check_alias(e.args[1], target, name);
        check_alias(e.args[2], target, name);
        return;
    }
    if (h.op == Op::Call && type(value).aggregate() && type(value).relocatable) {
        std::vector<Access> paths;
        if (h.member_call) {
            auto head = e.args.front();
            if (p.symbols[h.symbol].borrowed())
                paths.emplace_back(path(head), tree.exprs[head].args[0]);
        }
        for (size_t i = 1; i < e.args.size(); ++i)
            if (type(e.args[i]).pointer())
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

// A fieldwise parameter finishes its field before the next argument.
// A later read of that new field is independent of the former object.
bool Analyzer::read_after(ExprId id, const Path &dest, const std::string &name, Span at, bool init,
                          std::vector<Path> &ready) {
    auto &h = p.expr(id);
    auto &e = tree.exprs[id];
    if (h.op == Op::Old || h.op == Op::Address)
        return false;
    if (h.op == Op::Conditional) {
        if (read_after(e.args[0], dest, name, at, init, ready))
            return true;
        if (auto n = number(e.args[0]))
            return read_after(e.args[*n ? 1 : 2], dest, name, at, init, ready);
    }
    if (h.op == Op::Binary && (e.op.text == "&&" || e.op.text == "||")) {
        if (read_after(e.args[0], dest, name, at, init, ready))
            return true;
        if (auto n = number(e.args[0]); n && bool(*n) == (e.op.text == "||"))
            return false;
    }
    bool take = h.op == Op::Take;
    auto read = take ? e.args[0] : id;
    auto source = path(read);
    if (std::any_of(ready.begin(), ready.end(),
                    [&](const Path &field) { return field.contains(source); }))
        return false;
    if (dest.replaces(source)) {
        auto code = init   ? D::warn_init_at_read
                    : take ? D::warn_take_after_drop
                           : D::warn_read_after_drop;
        if (!seen.emplace(code, site(read)).second)
            return true;
        if (init)
            d.report(code, site(read), {text(read)}).note(D::note_ended, at, {name});
        else
            d.report(code, site(read), {text(read), name}).note(D::note_cleanup, at, {name});
        return true;
    }
    if (h.op == Op::Construct && p.symbols[h.symbol].attrs.fieldwise) {
        auto &f = p.symbols[h.symbol];
        for (size_t i = 1; i < e.args.size(); ++i) {
            if (read_after(e.args[i], dest, name, at, init, ready))
                return true;
            auto field = type(id).members.at(p.symbols[f.params[i]].name);
            auto part = dest;
            part.parts.push_back("." + std::to_string(field.index));
            ready.push_back(std::move(part));
        }
        return false;
    }
    if (h.op == Op::Array) {
        for (size_t i = 0; i < e.args.size(); ++i) {
            if (read_after(e.args[i], dest, name, at, init, ready))
                return true;
            auto part = dest;
            part.parts.push_back("[n" + std::to_string(i) + "]");
            ready.push_back(std::move(part));
        }
        return false;
    }
    // A field projection or access through a pointer evaluates only the
    // components that lead to it. The projected address by itself is harmless.
    for (auto child : e.args)
        if (read_after(child, dest, name, at, init, ready))
            return true;
    return false;
}

bool Analyzer::repairs(SymbolId function, size_t param) const {
    auto &s = p.symbols[function];
    if (s.foreign || !s.definition || param >= s.params.size())
        return false;
    auto body = p.definition(function).body;
    if (!body)
        return false;
    bool live = false;
    for (auto id : tree.statements[body].statements) {
        auto &stmt = tree.statements[id];
        if (stmt.kind == syntax::Stmt::Return)
            return live && (!stmt.expr || p.expr(stmt.expr).constant);
        if (stmt.kind != syntax::Stmt::Expression)
            return false;
        auto &e = tree.exprs[stmt.expr];
        if (p.expr(stmt.expr).op != Op::InitAt || p.expr(e.args[1]).symbol != s.params[param])
            return false;
        live = true;
    }
    return live;
}
void Analyzer::check_old_move(ExprId id, const Path &dest, Span cleanup) {
    ExprId moved;
    auto visit = [&](auto &&visit, ExprId id, bool saved) -> void {
        auto &h = p.expr(id);
        auto &e = tree.exprs[id];
        if (h.op == Op::Old)
            saved = true;
        if (h.op == Op::Conditional && number(e.args[0])) {
            visit(visit, e.args[0], saved);
            visit(visit, e.args[*number(e.args[0]) ? 1 : 2], saved);
        } else if (h.op == Op::Binary && (e.op.text == "&&" || e.op.text == "||") &&
                   number(e.args[0])) {
            visit(visit, e.args[0], saved);
            if (bool(*number(e.args[0])) != (e.op.text == "||"))
                visit(visit, e.args[1], saved);
        } else
            for (auto child : e.args)
                visit(visit, child, saved);
        if (!saved)
            return;
        if (h.transfer == Transfer::Relocate && path(id) == dest)
            moved = id;
        if (h.op == Op::Call && h.member_call &&
            p.symbols[h.symbol].receiver != syntax::Receiver::None &&
            !p.symbols[h.symbol].borrowed() && path(e.args.front()) == dest)
            moved = tree.exprs[e.args[0]].args[0];
        if (!moved)
            return;
        if (h.op == Op::InitAt && pointee(e.args[1]) == dest)
            moved = {};
        if (h.op == Op::Call && h.symbol) {
            for (size_t i = 1; i < e.args.size(); ++i)
                if (type(e.args[i]).pointer() && pointee(e.args[i]) == dest &&
                    repairs(h.symbol, i - 1 + h.member_call))
                    moved = {};
        }
    };
    visit(visit, id, false);
    if (!moved || !seen.emplace(D::warn_old_move, site(moved)).second)
        return;
    auto name = text(moved);
    old_moves.insert(site(moved));
    d.report(D::warn_old_move, site(moved), {name})
        .note(D::note_moved, site(moved), {name})
        .note(D::note_cleanup, cleanup, {name});
}
void Analyzer::check_replace(ExprId id) {
    auto &e = tree.exprs[id];
    bool init = p.expr(id).op == Op::InitAt;
    auto left = e.args[init ? 1 : 0], right = e.args.back();
    if (!init && !type(left).advanced)
        return;
    auto dest = init ? pointee(left) : path(left);
    if (!dest)
        return;
    auto name = init ? "*" + text(left) : text(left);
    if (init && p.expr(left).op == Op::Address)
        name = text(tree.exprs[left].args[0]);
    check_alias(right, dest, name);
    if (!init) {
        if (p.expr(left).op == Op::Variable && p.expr(left).root)
            return;
        check_old_move(id, dest, e.op.span);
    }
    std::vector<Path> ready;
    read_after(right, dest, name, e.op.span, init, ready);
}
} // namespace huc::front::warning

#include "front/diagnostics/Warnings.h"
#include <algorithm>
#include <deque>

namespace huc::front::warning {

std::optional<bool> Reachability::choice(ExprId condition) const {
    auto it = choices.find(condition);
    return it == choices.end() ? std::nullopt : std::optional(it->second != 0);
}

std::optional<mir::BlockId> Reachability::selected(const mir::Terminator &end) const {
    if (!end.selector)
        return {};
    auto it = choices.find(end.selector);
    if (it == choices.end())
        return {};
    return end.selected(it->second);
}

void Reachability::sequence(const Program &p, ExprId id) {
    auto &h = p.expr(id);
    auto &e = p.tree.exprs[id];
    auto &args = e.args;
    auto &result = expressions[id.index];
    if (h.type == never_type)
        result = Evaluation::Stops;
    if (h.op == Op::Unary && e.op.text == "!")
        if (auto known = choice(args[0]))
            choices[id] = !*known;
    const bool logical = e.short_circuit_binary();
    if (h.op == Op::Conditional || logical) {
        if (!finishes(args[0])) {
            result = Evaluation::Interrupted;
            for (size_t j = 1; j < args.size(); ++j)
                expressions[args[j].index] = Evaluation::Skipped;
            return;
        }
        // A short-circuit expression can finish through one arm even if
        // the other never returns.
        auto yes = choice(args[0]);
        if (logical) {
            const bool decides = e.op.text == "||";
            if (yes == decides)
                expressions[args[1].index] = Evaluation::Skipped;
            else if (yes && !finishes(args[1]))
                result = Evaluation::Stops;
            // The right operand can also decide, whatever the left one is.
            auto right = choice(args[1]);
            if (yes == decides || right == decides || !finishes(args[1]))
                choices[id] = decides;
            else if (yes && right)
                choices[id] = !decides;
        } else {
            if (yes)
                expressions[args[*yes ? 2 : 1].index] = Evaluation::Skipped;
            if (!finishes(args[1]) && !finishes(args[2]))
                result = Evaluation::Stops;
        }
        return;
    }
    for (auto arg : args) {
        if (result == Evaluation::Interrupted)
            expressions[arg.index] = Evaluation::Skipped;
        else if (!finishes(arg))
            result = Evaluation::Interrupted;
    }
}

namespace {
using namespace mir;

struct FlagState {
    std::map<PlaceId, bool> values;
    std::set<PlaceId> escaped;

    void apply(const Body &body, const Instruction &op) {
        if (op.code == Code::Address && body.places[op.left].type == bool_type) {
            values.erase(op.left);
            escaped.insert(op.left);
        }
        if (op.code == Code::Live || op.code == Code::Dead)
            escaped.erase(op.dest);
        if (!op.dest || op.code == Code::Use || op.code == Code::Activate)
            return;
        auto &dest = body.places[op.dest];
        if (dest.type != bool_type || escaped.contains(op.dest) ||
            (!dest.tracked && dest.storage != Storage::Temporary))
            return;
        if (op.code == Code::Value || op.code == Code::Zero)
            values[op.dest] = op.bits != 0;
        else if ((op.code == Code::Copy || op.code == Code::Convert ||
                  (op.code == Code::Unary && op.text == "!")) &&
                 values.contains(op.left))
            values[op.dest] = values.at(op.left) != (op.code == Code::Unary);
        else if (op.code == Code::Binary && (op.text == "==" || op.text == "!=") &&
                 values.contains(op.left) && values.contains(op.right))
            values[op.dest] = (values.at(op.left) == values.at(op.right)) == (op.text == "==");
        else
            values.erase(op.dest);
    }

    bool merge(const FlagState &other) {
        auto count = escaped.size();
        escaped.insert(other.escaped.begin(), other.escaped.end());
        auto removed = std::erase_if(values, [&](auto &v) {
            auto it = other.values.find(v.first);
            return it == other.values.end() || it->second != v.second;
        });
        return removed || count != escaped.size();
    }
};

auto temporary_uses(const Body &body) {
    // A short circuit or conditional can build a temporary in one
    // block and use it in another. Retain it up to its consuming block.
    std::map<PlaceId, BlockId> uses;
    for (uint32_t i = 0; i < body.blocks.size(); ++i) {
        BlockId id{i};
        auto read = [&](PlaceId place) {
            if (!place || body.places[place].type != bool_type ||
                body.places[place].storage != Storage::Temporary)
                return;
            auto [it, added] = uses.emplace(place, id);
            if (!added && it->second != id)
                it->second = {}; // Several blocks may read the same temporary.
        };
        auto &block = body.blocks[id];
        for (auto &op : block.instructions) {
            read(op.left);
            read(op.right);
        }
        read(block.end.condition);
    }
    return uses;
}
} // namespace

// A local flag can guard a repair. Follow a value only when the flag
// cannot be written through an alias and all paths to the test agree.
// These are facts at one use, never constants for global initialization.
void Reachability::follow_flags(const Program &p, const mir::Body &body) {
    using namespace mir;
    struct Test {
        PlaceId flag;
        bool inverted;
    };
    std::map<ExprId, Test> tests;
    bool needed = false;
    for (auto &block : body.blocks) {
        auto id = block.end.selector;
        if (!id || choices.contains(id) || body.places[block.end.condition].type != bool_type)
            continue;
        needed = true;
        auto operand = id;
        bool inverted = false;
        while (p.expr(operand).op == Op::Unary && p.tree.exprs[operand].op.text == "!") {
            inverted = !inverted;
            operand = p.tree.exprs[operand].args.front();
        }
        auto &var = p.expr(operand);
        if (var.op != Op::Variable || var.type != bool_type)
            continue;
        auto found = body.bindings.find(var.symbol);
        if (found != body.bindings.end() && body.places[found->second].tracked)
            tests.emplace(id, Test{found->second, inverted});
    }
    if (!needed)
        return;

    const auto uses = temporary_uses(body);
    std::vector<std::optional<FlagState>> incoming(body.blocks.size());
    std::map<ExprId, bool> answers;
    std::deque<BlockId> work{BlockId{0}};
    incoming[0].emplace();
    while (!work.empty()) {
        auto id = work.front();
        work.pop_front();
        auto &block = body.blocks[id];
        auto facts = *incoming[id.index];
        auto &values = facts.values;
        for (auto &op : block.instructions)
            facts.apply(body, op);
        auto &end = block.end;
        std::optional<bool> known;
        if (end.selector && values.contains(end.condition))
            known = values.at(end.condition);
        std::erase_if(values, [&](auto &v) {
            if (body.places[v.first].tracked)
                return false;
            auto use = uses.find(v.first);
            return use == uses.end() || use->second == id;
        });
        auto send = [&](BlockId next) {
            if (!next)
                return;
            auto &prior = incoming[next.index];
            if (!prior) {
                prior = facts;
                work.push_back(next);
            } else if (prior->merge(facts))
                work.push_back(next);
        };
        if (known) {
            answers[end.selector] = *known;
            send(end.selected(*known));
            continue;
        }
        // Another incoming path may have invalidated a previous answer.
        answers.erase(end.selector);
        auto test = tests.find(end.selector);
        if (test == tests.end() || facts.escaped.contains(test->second.flag)) {
            each_next(block, send);
            continue;
        }
        auto [flag, inverted] = test->second;
        for (bool yes : {false, true}) {
            values[flag] = yes != inverted;
            send(end.selected(yes));
        }
    }
    choices.insert(answers.begin(), answers.end());
}

void Reachability::trace(const Program &p, const mir::Body &body) {
    std::vector<bool> reached(body.blocks.size());
    std::vector<mir::BlockId> work{{0}};
    while (!work.empty()) {
        auto id = work.back();
        work.pop_back();
        if (reached[id.index])
            continue;
        reached[id.index] = true;
        each_next(body.blocks[id], [&](mir::BlockId next) { work.push_back(next); });
    }
    auto reached_block = [&](mir::BlockId id) { return id && reached[id.index]; };
    // Process nested statements before their parents so we know whether
    // the initializer of a for loop can reach its condition.
    for (auto it = body.statements.rbegin(); it != body.statements.rend(); ++it) {
        auto &s = p.tree.statements[it->statement];
        if (!reached_block(it->begin))
            skipped.insert(it->statement);
        if (!reached_block(it->end))
            unfinished.insert(it->statement);
        if (s.init && s.expr && !finishes(s.init))
            expressions[s.expr.index] = Evaluation::Skipped;
        // Each update starts a new full expression, including its old operands.
        bool next = reached_block(it->update);
        for (auto expr : s.updates) {
            if (!next)
                expressions[expr.index] = Evaluation::Skipped;
            next = finishes(expr);
        }
    }
}

Reachability::Reachability(const Program &p, const mir::Unit &unit, const Sources &sources,
                           Diagnostics &d)
    : expressions(p.exprs.size()) {
    // An unresolved address can decide truth, but the linker supplies
    // its bits. It cannot select a numeric switch arm.
    constant::Evaluator evaluator(p, d, sources);
    auto decide = [&](ExprId test, bool numeric = false) {
        auto value = numeric ? evaluator.value(test) : evaluator.outcome(test);
        if (value.known() && !value.data.symbolic())
            choices[test] = value.data.bits;
    };
    p.each_checked_expression([&](ExprId id) {
        auto &e = p.tree.exprs[id];
        if (p.expr(id).op == Op::Conditional || e.short_circuit_binary())
            decide(e.args.front());
        if (e.short_circuit_binary())
            decide(e.args.back());
        sequence(p, id);
    });
    for (auto &s : p.tree.statements)
        if ((s.body || s.kind == syntax::Stmt::Switch) && s.expr && p.expr(s.expr).checked)
            decide(s.expr, s.kind == syntax::Stmt::Switch);
    auto constants = choices.size();
    for (auto &body : unit.bodies)
        if (body.symbol)
            follow_flags(p, body);
    if (choices.size() != constants) {
        std::ranges::fill(expressions, Evaluation::Completes);
        p.each_checked_expression([&](ExprId id) { sequence(p, id); });
    }
    for (auto &body : unit.bodies)
        if (body.symbol)
            trace(p, body);
}
} // namespace huc::front::warning

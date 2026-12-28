#include "huc/front/Mir.h"

namespace huc::mir {

// Only a cycle of required expansions is impossible. Calling a non-inline
// helper, a virtual slot or a plain function value breaks the cycle.
void check_inline_calls(const Unit &unit, const Program &p, Diagnostics &d) {
    struct Edge {
        SymbolId target;
        Span site;
    };
    enum class Visit { New, Active, Done };
    struct Node {
        std::vector<Edge> edges;
        size_t next = 0;
        Visit state = Visit::New;
    };
    std::map<SymbolId, Node> graph;
    for (auto &body : unit.bodies) {
        if (!body.symbol || !p.symbols[body.symbol].attrs.inline_)
            continue;
        auto &node = graph[body.symbol];
        for (auto &block : body.blocks) {
            for (auto &op : block.instructions) {
                if (op.code == Code::Call && op.symbol && op.slot < 0 &&
                    p.symbols[op.symbol].attrs.inline_)
                    node.edges.push_back({op.symbol, op.span});
            }
        }
    }
    std::vector<Node *> stack;
    for (auto &[id, root] : graph) {
        if (root.state != Visit::New)
            continue;
        stack.push_back(&root);
        while (!stack.empty()) {
            auto &node = *stack.back();
            node.state = Visit::Active;
            if (node.next == node.edges.size()) {
                node.state = Visit::Done;
                stack.pop_back();
                continue;
            }
            auto &edge = node.edges[node.next++];
            auto &callee = graph.at(edge.target);
            if (callee.state == Visit::New)
                stack.push_back(&callee);
            else if (callee.state == Visit::Active) {
                auto &sym = p.symbols[edge.target];
                d.report(D::err_inline_required, edge.site, {sym.name})
                    .note(D::note_declaration, sym.span, {sym.name});
                return;
            }
        }
    }
}
} // namespace huc::mir

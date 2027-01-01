#pragma once
#include "front/sema/Constants.h"
#include "huc/common/Numbers.h"
#include "huc/front/Mir.h"

namespace huc::front {
void warnings(const Program &, const mir::Unit &, const Sources &, Diagnostics &);

namespace warning {
// Compare declaration identities, preserving the boundary between an inline
// projection and an indirection that might designate independent storage.
struct Path {
    SymbolId root;
    ExprId saved;
    std::vector<std::string> parts;
    bool indirect = false;
    auto operator<=>(const Path &) const = default;
    explicit operator bool() const { return root || saved; }
    bool contains(const Path &) const;
};
struct Bytes {
    Span origin;
    std::string name;
    uint64_t size, alignment;
    Integer offset;
    ExprId field; // An inline array may be viewed through its owner.
};
using Access = std::pair<Path, ExprId>;

// All warnings use the same reachable edges. These facts are separate from
// the required ownership check, which considers both sides of a branch.
class Reachability {
    enum class Evaluation : uint8_t { Completes, Stops, Interrupted, Skipped };
    std::vector<Evaluation> expressions;
    std::map<ExprId, uint64_t> choices;
    std::set<StmtId> skipped, unfinished;
    std::optional<mir::BlockId> selected(const mir::Terminator &) const;
    void sequence(const Program &, ExprId);
    void follow_flags(const Program &, const mir::Body &);
    void trace(const Program &, const mir::Body &);

  public:
    Reachability(const Program &, const mir::Unit &, const Sources &, Diagnostics &);
    std::optional<bool> choice(ExprId condition) const;
    bool runs(ExprId id) const { return id && expressions[id.index] != Evaluation::Skipped; }
    bool finishes(ExprId id) const { return id && expressions[id.index] == Evaluation::Completes; }
    // An earlier operand can stop before the operation itself.
    bool interrupted(ExprId id) const { return expressions[id.index] == Evaluation::Interrupted; }
    bool runs(StmtId id) const { return id && !skipped.contains(id); }
    bool finishes(StmtId id) const { return id && !unfinished.contains(id); }
    template <class F> void each_next(const mir::Block &block, F visit) const {
        if (auto target = selected(block.end)) {
            if (*target)
                visit(*target);
        } else
            block.end.each_successor(visit);
    }
};

void discarded_values(const Program &, const mir::Unit &, const Sources &, Diagnostics &,
                      const Reachability * = nullptr);

class Analyzer {
    const Program &p;
    const syntax::Tree &tree;
    const Sources &sources;
    Diagnostics &d;
    SymbolId fn;
    std::set<std::pair<D, Span>> seen;
    const Reachability &flow;
    // A wide integer can carry an address. Exact copies share its source.
    std::vector<ExprId> origins;
    // The undefined operations of the current full expression.
    std::map<ExprId, constant::Issue> undefined;
    Span site(ExprId e) const { return tree.exprs[e].span; }
    std::string text(ExprId e) const { return std::string(sources.text(site(e))); }
    const Type &type(ExprId e) const { return p.types[p.expr(e).type]; }
    Path path(ExprId, unsigned depth = 0) const;
    Path pointee(ExprId, unsigned depth = 0) const;
    ExprId fixed(ExprId) const;
    std::string fingerprint(ExprId) const;
    ExprId address_origin(ExprId) const;
    void find_addresses();
    ExprId origin(ExprId id) const { return id ? origins[id.index] : ExprId{}; }
    void addresses(ExprId, std::vector<Access> &) const;
    std::optional<Integer> number(ExprId) const;
    std::optional<Bytes> bytes(ExprId, unsigned depth = 0) const;
    bool check_bytes(ExprId pointer, TypeId type, Span span, ExprId index = {});
    void check_operation(ExprId);
    // Whether the storage ends with the call of this function.
    bool owned(const Path &) const;
    void check_store(const Path &, ExprId value);
    void check_escape(ExprId, bool result);
    void check_alias(ExprId, const Path &, const std::string &);
    void check_replace(ExprId);
    void globals();
    // Visit each saved operand, then the ordinary expression. A visitor
    // sees an old marker as a use of an already evaluated value.
    template <class F> void each_evaluation(ExprId id, const F &visit) const {
        if (!flow.runs(id))
            return;
        bool next = true;
        p.each_old(id, [&](ExprId, ExprId operand) {
            if (next) {
                visit(operand);
                next = flow.finishes(operand);
            }
        });
        if (next)
            visit(id);
    }
    template <class F> void statements(StmtId, const F &) const;
    void expression(ExprId, bool address = false);
    // An unfinished Basic `=` selects its destination but never stores.
    bool only_selects(ExprId) const;
    void optional(const mir::Unit &);
    friend class OptionalChecks;

  public:
    Analyzer(const Program &p, const Sources &s, Diagnostics &d, const Reachability &flow)
        : p(p), tree(p.tree), sources(s), d(d), flow(flow) {}
    void run(const mir::Unit &);
};
} // namespace warning
} // namespace huc::front

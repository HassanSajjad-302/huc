#pragma once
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
    bool replaces(const Path &) const;
};
struct Bytes {
    Span origin;
    std::string name;
    uint64_t size = 0, alignment = 1;
    int64_t offset = 0;
};
using Access = std::pair<Path, ExprId>;
class Analyzer {
    const Program &p;
    const syntax::Tree &tree;
    const Sources &sources;
    Diagnostics &d;
    SymbolId fn;
    std::set<std::pair<D, Span>> seen;
    std::set<Span> old_moves;
    std::set<SymbolId> publishes;
    Span site(ExprId e) const { return tree.exprs[e].span; }
    std::string text(ExprId e) const { return std::string(sources.text(site(e))); }
    const Type &type(ExprId e) const { return p.types[p.expr(e).type]; }
    Path path(ExprId, unsigned depth = 0) const;
    Path pointee(ExprId, unsigned depth = 0) const;
    ExprId fixed(ExprId) const;
    std::string fingerprint(ExprId) const;
    void addresses(ExprId, std::vector<Access> &, unsigned depth = 0) const;
    std::optional<int64_t> number(ExprId) const;
    std::optional<Bytes> bytes(ExprId, unsigned depth = 0) const;
    void check_bytes(ExprId pointer, TypeId type, Span span, ExprId index = {});
    void check_escape(ExprId, bool result);
    void check_alias(ExprId, const Path &, const std::string &);
    void check_replace(ExprId);
    bool read_after(ExprId, const Path &, const std::string &, Span, bool, std::vector<Path> &);
    void check_old_move(ExprId, const Path &, Span);
    bool repairs(SymbolId, size_t) const;
    void globals();
    void statement(StmtId);
    void expression(ExprId, bool address = false);
    void empty_cleanup(const mir::Body &);
    void optional(const mir::Unit &);
    friend class OptionalChecks;

  public:
    Analyzer(const Program &p, const Sources &s, Diagnostics &d)
        : p(p), tree(p.tree), sources(s), d(d) {}
    void run(const mir::Unit &);
};
} // namespace warning
} // namespace huc::front

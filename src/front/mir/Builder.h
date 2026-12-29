#pragma once
#include "huc/front/Mir.h"

namespace huc::mir {
using front::Kind;
using front::Op;
using syntax::ExprId;
using syntax::StmtId;

struct Loop {
    BlockId exit, update;
    size_t keep;
    StmtId statement;
};

class Builder {
    Program &p;
    front::Types &types;
    const syntax::Tree &tree;
    Diagnostics &diag;
    const Sources &sources;
    Body body;
    BlockId current;
    std::vector<std::vector<PlaceId>> scopes;
    std::vector<Loop> loops;
    std::map<StmtId, BlockId> labels;
    std::vector<PlaceId> temporaries;
    std::map<ExprId, PlaceId> saved;
    unsigned depth = 0;
    struct Depth {
        Builder &b;
        Depth(Builder &b, Span span) : b(b) {
            if (++b.depth > 512)
                throw CompilerError("MIR", "nesting limit", span);
        }
        ~Depth() { --b.depth; }
    };

  public:
    Builder(Program &p, const Sources &s, Diagnostics &d)
        : p(p), types(p.types), tree(p.tree), diag(d), sources(s) {
        current = body.blocks.add();
        scopes.emplace_back();
    }
    Body function(SymbolId);
    Body destructor(TypeId);
    Body startup(bool shutdown);

  private:
    TypeId type(PlaceId slot) const { return body.places[slot].type; }
    Span span(ExprId e) const { return tree.exprs[e].span; }
    bool tracked(PlaceId slot) const { return slot && body.places[slot].tracked; }
    bool direct(PlaceId id) const { return id && (tracked(id) || body.places[id].parent); }
    BlockId block() { return body.blocks.add(); }
    bool open() const { return body.blocks[current].end.kind == End::Open; }
    void end(Terminator);
    void jump(BlockId target, Span site, unsigned unroll = 0);
    void branch(PlaceId value, BlockId yes, BlockId no, Span span, ExprId selector = {},
                int hint = 0);
    Instruction &emit(Code code, Span site, PlaceId dest = {}, PlaceId a = {}, PlaceId b = {});
    PlaceId add(TypeId, Storage, Span, SymbolId sym = {}, bool tracked = false);
    PlaceId local(SymbolId sym, Storage storage);
    PlaceId temporary(TypeId, Span, bool owned = false);
    void activate(PlaceId, Span);
    void end_lifetime(PlaceId, Span);
    void clean(PlaceId, Span);
    void exit_scopes(size_t keep, Span, PlaceId exclude = {});
    void begin_expression(ExprId);
    void finish_expression(Span);
    PlaceId condition(ExprId);
    void statement(StmtId);
    void handle_if(StmtId);
    void handle_loop(StmtId);
    void handle_switch(StmtId);
    void handle_return(StmtId);
    PlaceId place(ExprId, bool whole_store = false);
    PlaceId variable(SymbolId, Span);
    PlaceId address(PlaceId, Span, TypeId pointer = {});
    PlaceId indirect(PlaceId, Span);
    PlaceId field(PlaceId, SymbolId, Span);
    PlaceId subobject(PlaceId, TypeId, uint64_t offset, Span);
    PlaceId indexed(PlaceId, PlaceId, Span, bool ptr = false, ExprId subscript = {});
    PlaceId value(ExprId);
    PlaceId argument(ExprId, TypeId);
    PlaceId scalar(TypeId, uint64_t, Span);
    void build(ExprId, PlaceId);
    void evaluate(ExprId, PlaceId);
    void store(PlaceId to, PlaceId from, Span, bool move = false, bool exact = true);
    void assign(ExprId, PlaceId);
    void call(ExprId, PlaceId);
    void invoke(SymbolId, PlaceId, std::vector<PlaceId>, Span, int slot = -1);
    void construct(ExprId, PlaceId);
    void default_init(PlaceId, Span);
    void copy(PlaceId to, PlaceId from, Span);
    void slice(ExprId, PlaceId);
    void initialize_fields(SymbolId);
    void set_table(PlaceId, Span);
    PlaceId save_table(PlaceId, Span, bool inexact);
    void drop_part(PlaceId, Span);
    void repeat(TypeId array, Span, bool reverse, const std::function<void(PlaceId)> &element);
    std::vector<SymbolId> access_path(ExprId) const;
    PlaceId store_owner(ExprId);
    void inspect_call(ExprId);
};
} // namespace huc::mir

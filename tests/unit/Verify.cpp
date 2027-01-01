#include "front/mir/Builder.h"
#include "support/Fixture.h"

namespace {
using namespace huc;
using namespace huc::mir;

void rejects(const Body &body, const Program &p, std::string_view reason) {
    try {
        verify(body, p);
    } catch (const CompilerError &error) {
        CHECK(error.pass == "MIR verifier");
        if (error.what() != reason)
            throw;
        return;
    }
    throw std::runtime_error("MIR checker accepted " + std::string(reason));
}

TEST(mir_empty_loop) {
    test::Fixture f(R"(
fn forever()->never { for (;;) {} }
fn arithmetic()->i32 { return forever()+1; }
fn negated()->i32 { return -forever(); }
fn skip(yes:bool)->bool { return yes || forever(); }
fn choose(yes:bool)->i32 { return yes ? 42 : forever(); }
)");
    f.valid();
    CHECK(f.ir.bodies.front().places.size() == 0);
}
TEST(mir_reject_broken_switch) {
    test::Fixture f(R"(fn f(k:bool)->i32{
        switch(k){case true{return 1;}case false{return 0;}}
    })");
    f.valid();
    auto b = f.ir.bodies.front();
    auto &dispatch = b.blocks[BlockId{0}].end;
    CHECK(dispatch.kind == End::Switch && dispatch.arms.size() == 2 && !dispatch.yes);
    auto selector = dispatch.selector;
    CHECK(selector && f.program.expr(selector).symbol == f.program.symbols[b.symbol].params[0]);
    dispatch.selector = syntax::ExprId{1000};
    rejects(b, f.program, "invalid source selector");
    dispatch.selector = selector;
    dispatch.arms[1].values[0] = 1;
    rejects(b, f.program, "invalid switch case");
    dispatch.arms.pop_back();
    rejects(b, f.program, "incomplete switch");
    dispatch.arms[0].target = BlockId{1000};
    rejects(b, f.program, "invalid switch arm");
}
TEST(mir_reject_bad_call) {
    test::Fixture f("fn identity(n:i32)->i32{return n;} fn main()->i32{return identity(3);}");
    f.valid();
    auto body = f.ir.bodies.at(1);
    for (auto &op : body.blocks[BlockId{0}].instructions)
        if (op.code == Code::Call) {
            body.places[op.args.at(0)].type = front::bool_type;
            rejects(body, f.program, "argument type mismatch");
            return;
        }
    throw std::runtime_error("missing call");
}
TEST(mir_cleanup_state_width) {
    // Several temporaries precede each new binding. Place IDs and
    // cleanup columns cannot coincide here, even in the first block.
    test::Fixture f(R"(
fn sum(mut a:i32,b:i32)->i32{
    let c:i32=(a+b)*(b-3);
    let mut d:i32=c+4;
    if(c<0){d+=a;}else{d+=b;}
    while(a>0){a-=1;d+=a*2;}
    return d;
}
fn untouched()->i32{return 42;}
)");
    f.valid();
    for (auto name : {"sum", "untouched"}) {
        auto body = Builder(f.program, f.sources, f.diags).function(f.symbol(name));
        verify(body, f.program);
        CHECK(check(body, f.program, f.diags));
        verify(body, f.program);
        size_t columns = 0;
        for (auto &place : body.places)
            columns += place.tracked;
        CHECK(columns < body.places.size());
        CHECK(columns == (body.params.empty() ? 0u : 4u));
        for (auto &block : body.blocks)
            if (block.reachable)
                CHECK(block.incoming.size() == columns);
        elaborate(body, f.program);
        verify(body, f.program);
    }
}
TEST(mir_reject_incomplete_flow) {
    test::Fixture f("fn f(x: i32) -> i32 { return x; }");
    f.valid();
    Body body;
    body.places.add({front::i32_type, Storage::Temporary});
    body.places.add({.type = front::i32_type, .storage = Storage::Local, .tracked = true});
    auto entry = body.blocks.add();
    auto exit = body.blocks.add();
    body.blocks[entry].end = {End::Jump, {}, {}, exit};
    body.blocks[exit].end = {End::Return};
    verify(body, f.program);

    body.stage = Stage::Checked;
    rejects(body, f.program, "unreachable entry block");
    body.blocks[entry].reachable = true;
    rejects(body, f.program, "incomplete cleanup state");
    body.blocks[entry].incoming = {State::Absent};
    rejects(body, f.program, "unreachable successor of a reachable block");
    body.blocks[exit].reachable = true;
    body.blocks[exit].incoming = {State::Absent};
    verify(body, f.program);
    body.blocks[exit].incoming.push_back(State::Absent);
    rejects(body, f.program, "incomplete cleanup state");
}
TEST(mir_reject_missing_cleanup) {
    test::Fixture f("struct A{fn drop(&mut self)->void{}} fn f(a:A)->void{}");
    f.valid();
    auto body = f.ir.bodies.at(1);
    auto &ops = body.blocks[BlockId{0}].instructions;
    std::erase_if(ops, [](auto &op) { return op.code == Code::Drop; });
    rejects(body, f.program, "cleanup omitted at a lifetime boundary");
}
TEST(mir_reject_missing_storage) {
    test::Fixture f("fn f(a:i32)->i32{return a;}");
    f.valid();
    auto body = f.ir.bodies.at(0);
    auto &ops = body.blocks[BlockId{0}].instructions;
    std::erase_if(ops, [](auto &op) { return op.code == Code::Live; });
    rejects(body, f.program, "access outside the storage lifetime");
}
TEST(mir_reject_missing_flag) {
    test::Fixture f(R"(struct A{fn drop(&mut self)->void{}}
fn f(mut a:A, b:bool)->void{if(b){drop a;}})");
    f.valid();
    auto body = f.ir.bodies.at(1);
    auto &param = body.places[body.params.front()];
    CHECK(param.flag);
    body.stage = Stage::Checked;
    rejects(body, f.program, "invalid active flag");
    body.stage = Stage::Final;
    param.flag = false;
    rejects(body, f.program, "missing cleanup flag");
}
TEST(mir_init_at_boundaries) {
    test::Fixture f(R"(
struct Pair { let a:i32; let b:i32; fn [fieldwise] init(&mut self,a:i32,b:i32); }
fn init_scalar(mut n:i32)->void { init_at(&n,n+1); }
fn init_copy(mut p:Pair)->void { init_at(&p,p); }
fn init_record(mut p:Pair)->void { init_at(&p,Pair(1,2)); }
)");
    f.valid();
    auto find = [](const Body &body, Code code) {
        auto &ops = body.blocks[BlockId{0}].instructions;
        auto it = std::find_if(ops.begin(), ops.end(), [=](auto &op) { return op.code == code; });
        CHECK(it != ops.end());
        return it - ops.begin();
    };
    auto &scalar = f.ir.bodies.at(1);
    CHECK(find(scalar, Code::Binary) < find(scalar, Code::BeginInit));
    auto copy = f.ir.bodies.at(2);
    CHECK(find(copy, Code::Observe) < find(copy, Code::BeginInit));
    CHECK(find(copy, Code::BeginInit) < find(copy, Code::CommitCopy));
    auto &record = f.ir.bodies.at(3);
    CHECK(find(record, Code::BeginInit) < find(record, Code::Field));
    auto &ops = copy.blocks[BlockId{0}].instructions;
    std::erase_if(ops, [](auto &op) { return op.code == Code::BeginInit; });
    rejects(copy, f.program, "unpaired Basic copy");
}

TEST(mir_verify_nested_guards) {
    test::Fixture f(R"(
struct Item { fn [fieldwise] init(&mut self); fn drop(&mut self) -> void {} }
struct Pair { let mut x: Item; let mut y: Item; }
struct Outer { let mut pair: Pair; let mut sibling: Item; }
fn consume(mut x: Pair) -> void {}
fn trial(mut t: Outer, all: bool, one: bool) -> void {
    if (all) { consume(t.pair); }
    else if (one) { drop t.pair.x; }
}
)");
    f.valid();
    auto body = f.ir.bodies.at(3);
    size_t count = 0;
    for (auto &place : body.places)
        count += place.flag;
    CHECK(count == 2);
    bool nested = false, sibling = false;
    for (uint32_t i = 0; i < body.blocks.size(); ++i) {
        auto &ops = body.blocks[BlockId{i}].instructions;
        for (auto &op : ops) {
            if (op.code == Code::GuardedDrop && op.guards.size() == 2) {
                nested = true;
                auto saved = op.guards;
                op.guards.erase(op.guards.begin());
                rejects(body, f.program, "destruction or relocation without a live root");
                op.guards = saved;
            }
            if (op.code == Code::Drop && body.places[op.dest].parent &&
                f.program.symbols[body.places[op.dest].symbol].name == "sibling") {
                sibling = true;
                op.code = Code::Select;
                rejects(body, f.program, "missing field cleanup");
                op.code = Code::Drop;
            }
        }
    }
    CHECK(nested && sibling);
    verify(body, f.program);
}

TEST(mir_one_guard_for_whole_child) {
    test::Fixture f(R"(
struct Item { fn [fieldwise] init(&mut self); fn drop(&mut self) -> void {} }
struct Inner { let mut x: Item; fn drop(&mut self) -> void {} }
struct Box { let mut inner: Inner; }
fn consume(t: Inner) -> void {}
fn f(mut box: Box, c: bool) -> void {
    if (c) { consume(box.inner); }
    else { drop box.inner.x; box.inner.x = Item(); }
}
)");
    f.valid();
    auto &body = f.ir.bodies.at(4);
    size_t flags = 0;
    for (auto &place : body.places)
        if (place.flag) {
            CHECK(place.symbol && f.program.symbols[place.symbol].name == "inner");
            ++flags;
        }
    CHECK(flags == 1);
}
} // namespace

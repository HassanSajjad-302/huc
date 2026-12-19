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
} // namespace

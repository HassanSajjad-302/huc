#include "huc/interp/Interpreter.h"
#include "support/Fixture.h"
#include "support/Programs.h"

namespace {
using namespace huc;
void same(std::string source, uint64_t expected) {
    test::Fixture input(source);
    input.valid();
    auto entry = input.symbol("main");
    auto r = interp::run(input.program, input.ir, {.function = entry}, input.diags);
    input.valid();
    CHECK(r.value.bits() == expected);
    test::Program native(OptimizationLevel::O0);
    native.source("module test;\n" + source);
    native.compile();
    auto res = driver::link(native.options);
    test::success(res);
    auto actual = driver::execute({native.options.output.string()});
    CHECK(actual.status == int(expected));
}
TEST(interpreter_recursive_calls) {
    same(R"(
fn sum(n:i32) -> i32 {
    if (n == 0) { return 0; }
    return n+sum(n-1);
}
fn main() -> i32 {
    let mut x:i32=0;
    for (let mut i:i32=0; i<5; i+=1) { x+=sum(i); }
    return x;
})",
         20);
}
TEST(interpreter_arrays_and_places) {
    same(R"(
fn inc(p:mut i32*) -> void { *p+=2; }
fn main()->i32 {
    let mut a: i32[3] = [1,2,40];
    inc(&a[2]);
    return a[2];
})",
         42);
}
TEST(interpreter_struct) {
    same(R"(
struct Pair {
    let a:i32;
    let b:i32;
    fn [fieldwise] init(&mut self, a:i32,b:i32);
    fn sum(&self)->i32 { return self.a+self.b; }
}
fn main()->i32 {
    let p:Pair=Pair(19,23);
    return p.sum();
})",
         42);
}
TEST(interpreter_independent_bodies) {
    test::Fixture f("fn main()->i32 { let n:i32=7;return n+2; }");
    f.valid();
    interp::Request r{.function = f.symbol("main")};
    auto run = [&](const mir::Unit &unit) {
        auto result = interp::run(f.program, unit, r, f.diags);
        f.valid();
        return result.value.bits();
    };
    CHECK(run(f.ir) == 9);
    auto copy = f.ir;
    auto &body = copy.bodies.at(copy.functions.at(r.function));
    for (auto &op : body.blocks[mir::BlockId{0}].instructions)
        if (op.code == mir::Code::Value && op.bits == 7)
            op.bits = 40;
    mir::verify(body, f.program);
    CHECK(run(copy) == 42);
    CHECK(run(f.ir) == 9);
}

TEST(interpreter_observation_budget) {
    test::Fixture f(R"(
fn next(n:i32)->i32 {return n+1;}
fn main()->i32{
    let mut value:i32=0;
    while (value<42){value=next(value);}
    return value;
}
)");
    f.valid();
    interp::Request r{.function = f.symbol("main")};
    interp::Evaluator evaluator(f.program, f.ir);
    // First execute the full body to capture a binding. The same evaluator
    // can later decode that body for ordinary or observed calls.
    auto capture = r;
    capture.retain = true;
    for (auto [sym, place] : f.ir.function(r.function)->bindings)
        if (f.program.symbols[sym].name == "value")
            capture.capture = sym;
    auto captured = evaluator.run(capture, f.diags);
    f.valid();
    CHECK(captured.retained && captured.retained->value.bits() == 42);
    auto plain = evaluator.run(r, f.diags);
    f.valid();
    CHECK(plain.value.bits() == 42);
    r.max_steps = plain.steps;
    bool saw_value = false;
    r.observe = [&](const interp::Stop &stop) {
        for (auto &v : stop.variables)
            if (f.program.symbols[v.symbol].name == "value" && v.value.bits() == 41)
                saw_value = true;
    };
    auto watched = evaluator.run(r, f.diags);
    f.valid();
    CHECK(saw_value && watched.steps == plain.steps && watched.value.bits() == 42);
    r.max_bytes = 4;
    auto small = evaluator.run(r, f.diags);
    f.valid();
    CHECK(small.value.bits() == 42);
}

TEST(interpreter_scalar_result_storage) {
    test::Fixture f(R"(
fn next()->i32{let [result] mut n:i32=1;let p:mut i32* = &n; *p+=1;return n;}
fn main()->i32{
    let mut sum:i32=0;
    for(let mut i:i32=0;i<100;i+=1){sum+=next();}
    return sum;
}
)");
    f.valid();
    interp::Request r{.function = f.symbol("main"), .max_bytes = 128};
    auto sum = interp::run(f.program, f.ir, r, f.diags);
    f.valid();
    CHECK(sum.value.bits() == 200);
}

TEST(interpreter_limits) {
    auto check = [](std::string source, D code) {
        test::Fixture f(source);
        f.valid();
        interp::Request r{.function = f.symbol("main")};
        r.max_steps = 10000;
        auto result = interp::run(f.program, f.ir, r, f.diags);
        CHECK(result.steps <= r.max_steps);
        f.expect(code);
    };
    check("fn main()->i32 { while(true) {} return 0; }", D::err_eval_limit);
    check("fn main()->i32 { return main(); }", D::err_eval_call_depth);
    check("fn q(n:i32)->i32{return 1/n;} fn main()->i32{return q(0);}", D::err_eval_zero_divisor);
    check("fn inc(n:i32)->i32{return n+1;} fn main()->i32{return inc(2147483647);}",
          D::err_eval_overflow);
    check("let mut n:i32=9; fn main()->i32{return n;}", D::err_eval_runtime);
}
} // namespace

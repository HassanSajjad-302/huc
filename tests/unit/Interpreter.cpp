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

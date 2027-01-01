#include "support/Staging.h"
#include <algorithm>

namespace {
using namespace huc;
using namespace test::staging;

TEST(stage_shared_helpers) {
    std::string code = R"(
fn1 put(r:meta::Name){
    return meta::local{
        #meta::module_before{fn helper()->i32{return 3;}}
        let $r:i32=helper();
    };
}
fn main()->i32{
    #put(.first);
    #put(.second);
    return first+second;
}
)";
    auto request = Huc1ExpandRequest{};
    request.root = "demo.huc1";
    auto &input = request.overlays[request.root];
    input = "module demo;\n" + code;
    auto s = huc1_expand(request);
    auto output = success(s);
    auto at = output.find("fn helper");
    CHECK(at != std::string::npos && output.find("fn helper", at + 1) == std::string::npos);
    auto file = s.sources().find(request.root).value();
    for (auto where : {input.find("#put"), input.rfind("#put")}) {
        auto ranges = s.expansions_at(file, where);
        CHECK(std::any_of(ranges.begin(), ranges.end(),
                          [&](auto &r) { return r.begin <= at + 3 && r.end > at + 3; }));
    }
    code.replace(code.find("return 3"), 8, "return as<i32>(source_line())");
    error(code, D::err_generated_position);
    error(R"(
fn f<N:i32>()->i32{
    #meta::module_before{fn helper()->i32{return $N;}}
    return helper();
}
fn main()->i32{return f<1>()+f<2>();}
)",
          D::err_generated_duplicate);
    error(R"(
fn f<>()->i32{#meta::module{fn helper()->i32{return 42;}}return helper();}
fn main()->i32{return f();}
)",
          D::err_pending_output);
    error("#meta::module{let1 n:i32=1;}#meta::module{let1 n:i32=1;}", D::err_generated_duplicate);
}

TEST(stage_header_rules) {
    auto box = std::string("struct Box<T:auto>{let value:T;fn get(&self)->T;}\n");
    auto impl = std::string("impl Box<U:auto>{fn get(&self)->U{return self.value;}}\n");
    auto use = std::string("let b:Box<i32> = Box<i32>(5);\n");
    success(expand(box + impl + use + "fn test()->i32{return b.get();}"));
    error(box + "impl Bax<T:auto>{}", D::err_generic_impl);
    error(box + "impl Box<T:auto,U:auto>{}", D::err_generic_impl);
    error(box + use + impl, D::err_late_impl);
    error("fn f()->void{struct Box<T:auto>{let n:T;}}", D::err_family_scope);
    error("struct S{let x<T:auto>{let x:T=0;}}", D::err_family_scope);
    error("struct S{fn1 x(){return meta::local{};}}", D::err_family_scope);
    error("fn [export,callconv(c)] f<T:auto>(x:T)->T{return x;}", D::err_generic_export);
    error("fn [export,callconv(c)] f(x:i32)->i32{return x;}fn f(x:f64)->f64{return x;}",
          D::err_generic_export);
    error("fn f<>(x:mut ? i32*)->i32{return *x;}", D::err_permission_token);
    error("fn f(x:mut? i32*)->i32{return *x;}", D::err_permission_family);
    error("fn f<>(x:i32*)->mut? i32*{return x;}", D::err_permission_position);
    error(R"(
fn f<>(a:mut? i32*,b:mut<a> i32*)->i32{return *a+*b;}
fn g()->i32{let mut x:i32=5;let y:i32=6;return f(&x,&y);}
)",
          D::err_permission_mismatch);
}

TEST(stage_variable_and_phase_rules) {
    error("struct1 S{let n:i32;}", D::err_phase_keyword);
    error("if1(true){return 1;}", D::err_phase_context);
    error("fn1 f(){return meta::local{return 1;};}#f();", D::err_insertion_context);
    error("let1 [noinit] mut n:i32;", D::err_compiler_binding);
    error("let mut x<T:auto>{let x:T=0;}", D::err_generic_let_header);
    error("let x<T:auto>:T{let x:T=0;}", D::err_generic_let_header);
    error(R"(
fn1 make(){return meta::local{let x:i32=1;};}
let x<T:auto>{#make();}
fn test()->i32{return x<i32>;}
)",
          D::err_generic_let_insertion);
    error(R"(
let x<N:i32>{ if1(N==0){let x:i32=x<1>;}else{let x:i32=x<0>;} }
fn test()->i32{return x<0>;}
)",
          D::err_variable_cycle);
    error(R"(
fn call<F:fn()->i32>(run:bool)->i32{if(run){return F();}return 1;}
fn test()->i32{return call<null>(false);}
)",
          D::err_retained_null_call);
    error(R"(
struct Node;
fn query<T:auto>()->usize{return size_of<T>();}
let1 n:usize=query<Node>();
struct Node{let value:i32;}
)",
          D::err_completion_context);
}

TEST(stage_count_and_lookup_errors) {
    error("fn test()->i32{return missing<i32,3>(1);}", D::err_unknown_name);
    error("import std;fn test()->void{let x:std::Vektor<i32>;}", D::err_unknown_name);
    error("fn test(n:usize)->void{let mut a:i32[n];}", D::err_array_length);
    error("let1 n:i32=2;fn f()->void{let mut data:i32[n*2];}", D::err_array_length);
    for (auto text : {"0", "-1", "false", "3i32"}) {
        error("fn f()->void{let mut data:i32[" + std::string(text) + "];}", D::err_array_length);
    }
    success(expand("let1 n:i32=2;fn f()->void{let mut data:i32[as<usize>(n*2)];}"));
    error(R"(
struct S<N:i32>{let [bits(N)] mut a:u32;}
fn test()->void{let s:S<-3>;}
)",
          D::err_phase_attribute);
    auto user = expand(R"(
import std;
fn f()->void{let v:std::Vector<i32>;#std::each(v,.x):{}}
)");
    CHECK(!user.succeeded() && user.diagnostics().back().id == D::err_user);
    auto &notes = user.diagnostics().back().notes;
    CHECK(std::any_of(notes.begin(), notes.end(), [&](auto &note) {
        return note.span && user.sources()[note.span.file].logical_name == "sample.huc1" &&
               user.sources().text(note.span) == "each";
    }));
}

TEST(stage_diagnostic_locations) {
    error("fn f<T:auo>(x:T)->T{return x;}", D::err_unknown_name);
    error("fn f<T:auto auto>(x:T)->T{return x;}", D::err_binder);
    error("fn f<u16:auto>(x:u16)->u16{return x;}", D::err_binder);
    error("struct Box<T:auto>{let v:T;}fn f()->void{let x:Box=Box<i32>(1);}",
          D::err_binder_deduction);
    error("struct Box<T:auto>{let v:T;}fn f()->void{let x:Box<5>;}", D::err_binder_kind);
    error("fn f()->void{let mut v:std::Vector<i32>;}", D::err_module_hidden);
    error("fn f()->void{#std::check(true);}", D::err_module_hidden);
    error("fn f()->void{for1(let mut i:i32=0;i<3;i+=1){}}", D::err_expected);
    auto make = std::string("fn1 make(n:meta::Name){return meta::local{let $n:i32=42;};}");
    error(make + "fn f()->void{make(.x);}", D::err_builder_call);
    error(make + "fn f()->void{#make(x);}", D::err_builder_name);
    error(make + "fn f()->void{#make();}", D::err_builder_call);
    error("fn1 no_result(){let n:i32=42;}#no_result();", D::err_builder_call);
    error("fn1 bad(x:i32){let y:i32=$x;return meta::local{};}#bad(42);", D::err_phase_context);
    auto missing = expand("fn1 bad(x:i32){return meta::local{let a:i32=x;};}#bad(42);");
    CHECK(!missing.succeeded() &&
          missing.diagnostics().back().detail.find("$x") != std::string::npos);
    auto typo = expand("fn run run()->i32{return 1;}");
    CHECK(!typo.succeeded());
    auto &diag = typo.diagnostics().back();
    CHECK(typo.sources().text(diag.span) == "run");
    CHECK(diag.message().find("before 'run'") != std::string::npos);
}
TEST(stage_probe_preserves_binding) {
    auto code = success(expand(R"(
fn fun(n:i32)->f64{return 9.0;}
fn narrow(n:i32)->i32{return n;}
fn size<T:auto>()->i32{return as<i32>(size_of<T>());}
fn test()->i32{
    let fun:fn(i32)->i32=narrow;
    return size<type_of(fun(3))>();
}
let width:i32=@test();
)"));
    CHECK(code.find("let width: i32 = 4;") != std::string::npos);
    success(expand(R"(
import std;
fn1 borrow<T:auto>(value:T){return meta::local{let ptr:$T* = &$value;};}
fn f(p:std::String*)->void{#borrow(*p);}
)"));
}

// An abstract structure is never a value. Its methods still use self as an
// operand, and the type of an operand may need a probe.
TEST(stage_probe_abstract_receiver) {
    run(R"(
fn larger<T:auto>(a:T,b:T)->T{return a>b?a:b;}
fn set<T:auto>(p:mut T*,v:T)->void{*p=v;}
fn twice(n:i32)->i32{return n*2;}
struct [virtual] Shape{
    let mut n:i32;
    fn init(&mut self,n:i32):n=n{}
    fn drop(&mut self)->void{set(&self.n,twice(self.n));}
    fn [abstract] area(&self)->i32;
    fn [virtual] most(&self)->i32{return larger(self.area()+self.n,twice(self.n));}
    fn grow(&mut self)->void{set(&self.n,self.n+1);}
    fn first(&self)->Shape*{return larger(&self,&self);}
}
struct Square:Shape{
    fn init(&mut self,n:i32):Shape(n){}
    fn [override] area(&self)->i32{return self.n*self.n;}
}
fn test<>()->i32{let mut s:Square=Square(3);s.grow();return s.first()->most();}
fn main()->i32{return test()==20&&@test()==20?0:1;}
)");
}
} // namespace

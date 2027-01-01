#include "support/Staging.h"

namespace {
using namespace huc;
using namespace test::staging;

TEST(stage_shadowed_declarations) {
    run(R"(
fn touch<>(p:mut? i32*)->i32{
    {let p:bool=false;if(p){return 0;}}
    if1(meta::is_writable(p)){*p+=1;}
    return *p;
}
fn main()->i32{
    let1 x:i32=15;
    let mut r:i32=0;
    {let x:i32=x+11; r=x;}
    let mut n:i32=r+x;
    {let1 n:u8=1; if1(n!=1){@meta::error("wrong shadow");}}
    return touch(&n)-42;
}
)");
    error(R"(
struct Item<N:i32>{
    let n:i32;
    for1(let1 mut i:i32=0;i<2;i+=1){
        if1(i==N){fn get(&self)->i32{return self.n+i;}}
    }
}
fn main()->i32{let v:Item<1> = Item<1>(42);return v.get();}
)",
          D::err_compiler_capture);
}

TEST(stage_loop_declarations) {
    run(R"(
fn bytes<T:auto>(v:T)->i32{return as<i32>(size_of<T>());}
fn main()->i32{
    for1(let1 mut i:i32=0;i<2;i+=1){
        let1 only_this_round:i32=i;
        if1(only_this_round==0){
            for1(let1 mut j:i32=0;j<1;j+=1){let x:u16=38;}
        }else{let width:i32=bytes(x);}
    }
    let1 mut k:i32=0;
    while1(k<1){let n:i32=as<i32>(x)+width;k+=1;}
    return n+as<i32>(@size_of<type_of(x)>())-42;
}
)");
    for (auto hidden : {"i", "temp", "inner"})
        error("fn test()->i32{for1(let1 mut i:i32=0;i<1;i+=1){let1 temp:i32=2;"
              "{let inner:i32=3;}}return " +
                  std::string(hidden) + ";}",
              D::err_unknown_name);
}

// A compiler loop, a condition or an insertion can write arms. The else after
// it belongs to the switch, and anywhere else it has no place.
TEST(stage_switch_arms) {
    run(R"(
fn1 arms<N:i32>(body:meta::Block){
    let mut all:meta::Code=meta::local{};
    for(let mut i:i32=3;i<N;i+=1){all=meta::local{$all case $i{$body}};}
    return all;
}
fn pick<N:i32>(x:i32)->i32{
    switch(x){
        for1(let1 mut i:i32=0;i<N;i+=1){#meta::local{case $i{return $i*10;}}}
        else{return -1;}
    }
}
fn walk<N:i32>(x:i32)->i32{
    let1 mut i:i32=0;
    switch(x){
        while1(i<N){#meta::local{case $i{return $i+1;}} i+=1;}
        #arms<5>():{if(x==3){return 30;}else{return 40;}}
        else{return -2;}
    }
}
fn choose<B:bool>(x:i32)->i32{
    switch(x){
        if1(B){case 1{return 1;}}else if1(!B){case 2{return 2;}}else{case 3{return 3;}}
        #meta::local{case 4{return 4;}}
        else{return -3;}
    }
}
fn main()->i32{
    let loops:bool=pick<2>(1)==10&&pick<2>(2)==-1;
    let calls:bool=walk<2>(1)==2&&walk<2>(3)==30&&walk<2>(4)==40&&walk<2>(5)==-2;
    let parts:bool=choose<true>(1)==1&&choose<true>(2)==-3&&choose<false>(2)==2&&choose<true>(4)==4;
    return loops&&calls&&parts&&@pick<2>(1)==10&&@choose<true>(3)==-3?0:1;
}
)");
    for (auto body : {
             "for1(let1 mut i:i32=0;i<1;i+=1){y+=1;}else{y=5;}",
             "if(y==1){y=2;}for1(let1 mut i:i32=0;i<0;i+=1){}else{y=5;}",
             "if1(true){y=1;}else{y=2;}else{y=5;}",
             "#meta::local{y=1;}else{y=5;}",
             "switch(y){case 1{for1(let1 mut i:i32=0;i<0;i+=1){}else{y=5;}}else{}}",
         })
        error("fn f()->void{let mut y:i32=0;" + std::string(body) + "}", D::err_expected);
}

TEST(stage_loop_conflicts) {
    for (auto body : {
             "let i:i32=5;",
             "if1(true){let i:i32=5;}",
             "for1(let1 mut j:i32=0;j<1;j+=1){let i:i32=5;}",
             "#meta::local{let i:i32=5;}",
             "let k:i32=3;",
         })
        error("fn f()->void{let1 k:i32=5;for1(let1 mut i:i32=0;i<1;i+=1){" + std::string(body) +
                  "}}",
              D::err_duplicate_name);
    error("fn f()->void{let1 mut k:i32=0;while1(k<1){k+=1;let k:i32=3;}}", D::err_duplicate_name);
    error("let1 k:i32=5;for1(let1 mut i:i32=0;i<1;i+=1){let k:i32=3;}", D::err_duplicate_name);
    run(R"(
fn main()->i32{
    let k:i32=5;
    let mut sum:i32=0;
    for1(let1 mut i:i32=0;i<1;i+=1){
        let1 k:i32=3;
        {let i:i32=34;sum+=i+k;}
    }
    return sum+k-42;
}
)");
}

TEST(stage_live_values_and_snapshots) {
    Huc1ExpandRequest req;
    req.root = "memory.huc1";
    req.overlays[req.root] = R"(module memory;
fn1 save(n:i32){return meta::local{let before:i32=$n;};}
fn capture<>()->i32{
    let1 mut n:i32=20;
    let1 p:mut i32* = &n;
    let1 saved:meta::Code=#save(n);
    {let1 n:i32=7;*p=22;}
    #saved;
    return before+n;
}
fn main()->i32{return capture<>()-42;}
)";
    auto plain = success(huc1_expand(req));
    std::vector<CompilerVariable> values;
    req.observe = [&](const StageStop &event) {
        for (auto &frame : event.frames)
            for (auto &value : frame.variables)
                if (value.name == "n" && value.writable && value.bits)
                    values.push_back(value);
    };
    auto observed = success(huc1_expand(req));
    CHECK(plain == observed);
    CHECK(!values.empty() && values.front().bits == 20 && values.back().bits == 22);
    CHECK(values.front().object == values.back().object);
    test::Program app(OptimizationLevel::O0);
    app.source(observed);
    app.compile();
    CHECK(app.run().empty());
}

TEST(stage_sole_old_operand) {
    run(R"(
fn read(n:i32)->i32{return n+1;}
fn get<>()->i32{let n:i32=41;return read(old n);}
fn main()->i32{return @get<>()-42;}
)");
}
} // namespace

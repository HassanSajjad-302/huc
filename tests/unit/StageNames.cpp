#include "support/Staging.h"
#include <algorithm>

namespace {
using namespace huc;
using namespace test::staging;

// Programs of several modules. The last source is the root.
using Files = std::vector<std::pair<std::string, std::string>>;
Huc1ExpandResult expand_files(const Files &files) {
    Huc1ExpandRequest request;
    for (auto &[name, text] : files) {
        request.root = name + ".huc1";
        request.overlays[request.root] = "module " + name + ";\n" + text;
    }
    return huc1_expand(request);
}
void run_files(const Files &files) {
    auto output = success(expand_files(files));
    test::Program program(OptimizationLevel::O0);
    program.source(output);
    program.compile();
    CHECK(program.run().empty());
}
void rejects(const Files &files, D expected) {
    auto result = expand_files(files);
    if (result.succeeded())
        throw std::runtime_error("unexpected output: " + std::string(result.output()));
    if (result.diagnostics().back().id != expected)
        throw std::runtime_error(render(result.diagnostics().back(), result.sources()));
}

const std::string other = R"(
pub type Byte=u8;
pub struct Point{let mut x:i32;}
pub type Dot=Point;
pub struct Pair<A:auto,B:auto>{let mut a:A;let mut b:B;}
pub enum Color:u8{red,green}
pub let limit:i32=3;
pub let count:usize=3;
pub type Ptr=mut Point*;
struct Hidden{let mut x:i32;}
pub fn kind<T:auto>()->i32{return 1;}
)";
const std::string opening = R"(
import other as o;
extern "C" {
    typedef struct Info{int kind;} Info;
    enum Mode{fast,slow};
    typedef enum Mode Mode;
}
struct Near<T:auto>{let v:T;}
type Both=o::Pair<i32,i32>;
fn tag<T:auto>()->i32{return 1;}
)";

// A pattern selects by the type and not by the words that name it.
TEST(stage_pattern_names) {
    for (auto [pattern, request] : std::initializer_list<std::pair<const char *, const char *>>{
             {"o::Byte", "u8"},
             {"o::Point", "o::Point"},
             {"o::Point", "o::Dot"},
             {"o::Dot", "o::Point"},
             {"o::Ptr", "mut o::Point*"},
             {"o::Point[3]", "o::Point[3]"},
             {"o::Point[o::count]", "o::Point[3]"},
             {"fn(o::Point)->void", "fn(o::Point)->void"},
             {"o::Pair<o::Dot,i32>", "o::Pair<o::Point,i32>"},
             {"Near<o::Pair<i32,c::Info>>", "Near<o::Pair<i32,c::Info>>"},
             {"Both", "o::Pair<i32,i32>"},
             {"o::Color", "o::Color"},
             {"c::Info", "c::struct_Info"},
             {"c::struct_Info", "c::Info"},
             {"c::Info*", "c::Info*"},
             {"c::Mode", "c::Mode"}}) {
        auto text = opening + "fn tag<><" + pattern +
                    ">()->i32{return 0;}fn main()->i32{return tag<" + request + ">();}";
        run_files({{"other", other}, {"app", text}});
    }
    run_files({{"other", other}, {"app", R"(
import other as o;
fn tag<T:auto,N:i32,C:o::Color>()->i32{return 1;}
fn tag<T:auto,C:o::Color><T,o::limit,C>()->i32{return 2;}
fn tag<T:auto><T*,3,o::Color::green>()->i32{return 3;}
fn main()->i32{
    return tag<i32*,3,o::Color::green>()==3 && tag<i32*,3,o::Color::red>()==2 &&
           tag<i32,4,o::Color::green>()==1?0:1;
})"}});
    // Structures, variables and builders select in the same way.
    run_files({{"other", other}, {"app", R"(
import other as o;
struct Holder<T:auto>{let v:T;fn number(&self)->i32;}
struct Holder<><o::Color>{let v:o::Color;fn number(&self)->i32;}
impl Holder<T:auto>{fn number(&self)->i32{return 1;}}
impl Holder<><o::Color>{fn number(&self)->i32{return 2;}}
let size<T:auto>{let size:i32=1;}
let size<><o::Dot>{let size:i32=3;}
fn1 give<T:auto>(x:T){return meta::local{return 1;};}
fn1 give<><o::Point>(x:o::Point){return meta::local{return 4;};}
fn four(p:o::Point)->i32{#give(p);}
fn main()->i32{
    let h:Holder<o::Color>=Holder<o::Color>(o::Color::red);
    return h.number()+size<o::Point>+four(o::Point(1))-9;
})"}});
    run(R"(
struct Later;
fn tag<T:auto>()->i32{return 1;}
fn tag<><Later*>()->i32{return 0;}
struct Later{let n:i32;}
fn main()->i32{return tag<Later*>();}
)");
}

// An alias is as exact as the type it stands for.
TEST(stage_pattern_aliases) {
    run(R"(
struct Node{let n:i32;}
struct Ring<T:auto,N:usize>{let mut v:T[N];}
type Ptr=mut Node*;
type Small=Ring<u8,4>;
type Row=i32[4];
type Call=fn(i32)->i32*;
type Far=(fn(i32)->i32*)*;
type Deep=(mut i32*)*;
fn tag<T:auto>()->i32{return 1;}
fn tag<T:auto><mut T*>()->i32{return 2;}
fn tag<T:auto><Ring<T,4>>()->i32{return 3;}
fn tag<T:auto,N:usize><T[N]>()->i32{return 4;}
fn tag<T:auto><fn(T)->i32*>()->i32{return 5;}
fn tag<T:auto><T*>()->i32{return 6;}
fn tag<><Ptr>()->i32{return 12;}
fn tag<><Small>()->i32{return 13;}
fn tag<><Row>()->i32{return 14;}
fn tag<><Call>()->i32{return 15;}
fn tag<><Far>()->i32{return 16;}
fn tag<><Deep>()->i32{return 17;}
fn main()->i32{
    if(tag<mut Node*>()!=12 || tag<mut i32*>()!=2){return 1;}
    if(tag<Ring<u8,4>>()!=13 || tag<Ring<i8,4>>()!=3 || tag<Ring<u8,5>>()!=1){return 2;}
    if(tag<i32[4]>()!=14 || tag<i32[5]>()!=4){return 3;}
    if(tag<fn(i32)->i32*>()!=15 || tag<fn(u8)->i32*>()!=5){return 4;}
    if(tag<(fn(i32)->i32*)*>()!=16 || tag<(fn(u8)->i32*)*>()!=6){return 5;}
    return tag<(mut i32*)*>()==17 && tag<i32**>()==6?0:6;
}
)");
    // Two names for one family, and the same type in two files.
    auto lib = std::string("pub struct Pair<A:auto,B:auto>{let mut a:A;let mut b:B;}"
                           "pub fn kind<T:auto>()->i32{return 1;}"
                           "fn kind<T:auto><Pair<T,i32>>()->i32{return 2;}");
    auto app = std::string("import lib as l;pub struct Mine{let mut x:i32;}"
                           "fn tag<T:auto>()->i32{return 1;}"
                           "fn tag<T:auto><l::Pair<T,i32>>()->i32{return 2;}");
    run_files({{"lib", lib},
               {"app", app + "specialize lib fn kind<><Pair<app::Mine,i32>>()->i32{return 3;}"
                             "fn main()->i32{return l::kind<l::Pair<Mine,i32>>()+"
                             "l::kind<l::Pair<u8,i32>>()-5;}"}});
    rejects({{"lib", lib}, {"app", app + "fn tag<T:auto><lib::Pair<u8,T>>()->i32{return 3;}"}},
            D::err_specialization_overlap);
}

// A value selects by what it is and not by how it is written.
TEST(stage_pattern_values) {
    for (auto [binder, pattern, request] :
         std::initializer_list<std::array<const char *, 3>>{{"i32", "-3", "-3"},
                                                            {"i64", "1+2", "3"},
                                                            {"u8", "0xFF", "255"},
                                                            {"usize", "size_of<i32>()", "4"},
                                                            {"f32", "-0.1", "-0.1"},
                                                            {"fn(i32)->i32", "plus", "plus"},
                                                            {"auto", "-3", "-3"},
                                                            {"auto", "!false", "true"},
                                                            {"auto", "'a'", "'a'"},
                                                            {"auto", "3u8", "3u8"},
                                                            {"auto", "Form::box", "Form::box"},
                                                            {"auto", "Key(1,2)", "Key(1,2)"},
                                                            {"auto", "(table[1])", "7"},
                                                            {"auto", "size<u8>", "5"},
                                                            {"auto", "5", "size<u8>"}})
        run(std::string("struct Key{let a:i32;let b:i32;}enum Form:u8{disc,box}"
                        "let table:i32[2]=[6,7];let size<T:auto>{let size:i32=5;}"
                        "fn plus(a:i32)->i32{return a+1;}fn tag<N:") +
            binder + ">()->i32{return 1;}fn tag<><" + pattern +
            ">()->i32{return 0;}fn main()->i32{return tag<" + request + ">();}");
    // The type of a value can depend on another argument.
    run(R"(
struct Ring<T:auto,N:usize>{let mut v:T[N];}
fn tag<T:auto,N:T>()->i32{return 1;}
fn tag<T:auto><T,-3>()->i32{return 2;}
fn tag<><i8,-3>()->i32{return 3;}
fn size<T:auto>()->i32{return 1;}
fn size<C:auto,T:auto><C<T,2>>()->i32{return 2;}
fn size<T:auto><Ring<T,2+2>>()->i32{return 4;}
fn size<T:auto,N:usize><(T*)[N]>()->i32{return as<i32>(N);}
fn main()->i32{
    if(tag<i64,-3>()!=2 || tag<i8,-3>()!=3 || tag<i8,3>()!=1){return 1;}
    return size<Ring<u8,2>>()==2 && size<Ring<u8,4>>()==4 && size<Ring<u8,5>>()==1 &&
           size<i32*[9]>()==9?0:2;
}
)");
    error(R"(
fn tag<N:i32>()->i32{return 1;}
fn tag<><3>()->i32{return 2;}
fn tag<><1+2>()->i32{return 3;}
)",
          D::err_specialization_overlap);
}

TEST(stage_pattern_errors) {
    auto with = [&](std::string pattern) {
        return Files{{"other", other},
                     {"app", opening + "fn tag<><" + pattern + ">()->i32{return 0;}"}};
    };
    rejects(with("Missing"), D::err_unknown_name);
    rejects(with("o::Missing"), D::err_unknown_name);
    rejects(with("o::Hidden"), D::err_private_name);
    rejects(with("c::missing"), D::err_c_name);
    rejects(with("c::Info>()->i32{return 0;}fn tag<><c::struct_Info"),
            D::err_specialization_overlap);
    rejects({{"other", other},
             {"app", "fn tag<T:auto>()->i32{return 1;}"
                     "fn tag<><other::Point>()->i32{return 0;}"}},
            D::err_module_hidden);
}

// A pattern with the wrong number of entries could never match.
TEST(stage_pattern_entries) {
    const std::string families = "struct Pair<A:auto,B:auto>{let n:i32;}"
                                 "struct Row<Key:auto,Fields:meta::Args>{let n:i32;}"
                                 "fn tag<X:auto>()->i32{return 1;}";
    for (auto wrong :
         {"fn tag<><>()->i32{return 2;}", "fn tag<><i32,i32>()->i32{return 2;}",
          "fn tag<T:auto><Pair<T>>()->i32{return 2;}",
          "fn tag<><Pair<i32,i32,i32>*>()->i32{return 2;}",
          "fn tag<Rest:meta::Args><Row<Rest>>()->i32{return 2;}", "struct Row<><>{let n:i8;}"})
        error(families + wrong, D::err_specialization_header);
    error(families + "fn tag<><i32[3-3]>()->i32{return 2;}", D::err_array_length);
    error(families + "fn tag<><i32]>()->i32{return 2;}", D::err_expected);
    run(families + R"(
struct Tuple<Types:meta::Args>{let n:i32;}
struct Tuple<><>{let n:i8;}
fn tag<K:auto><Row<K>>()->i32{return 2;}
fn tag<K:auto,Rest:meta::Args><Row<K,i32,Rest>>()->i32{return 3;}
fn tag<Rest:meta::Args><Pair<Rest>>()->i32{return 10+as<i32>(Rest.size());}
fn main()->i32{
    return tag<Row<i8>>()==2 && tag<Row<i8,i32>>()==3 && tag<Row<i8,i32,u8>>()==3 &&
           tag<Row<i8,u8>>()==1 && tag<Pair<i8,u8>>()==12 && size_of<Tuple<>>()==1?0:1;
}
)");
}

// The file that receives the code owns a generated specialization.
TEST(stage_generated_specializations) {
    for (auto inside : {true, false}) {
        auto code = std::string(R"(
pub fn1 own<T:auto>(){return meta::local{
    specialize other fn kind<><$T>()->i32{return 0;}
};}
)");
        auto builders = "pub import other;" + code;
        auto app = std::string("import other;import builders;") + (inside ? code : "") + R"(
pub struct Mine{let mut x:i32;}
#)" + (inside ? "own" : "builders::own") +
                   "<Mine>();fn main()->i32{return other::kind<Mine>();}";
        run_files({{"other", other}, {"builders", builders}, {"app", app}});
    }
    auto owner = std::string("import other as o;pub struct Mine{let mut x:i32;}"
                             "fn1 own<T:auto>(){return meta::local{"
                             "specialize other fn kind<><$T>()->i32{return 0;}};}");
    run_files(
        {{"other", other},
         {"app", owner + "#own<Mine*>();#own<o::Pair<Mine,i32>>();#own<fn(Mine)->void>();"
                         "fn main()->i32{return o::kind<Mine*>()+o::kind<o::Pair<Mine,i32>>()+"
                         "o::kind<fn(Mine)->void>();}"}});
    rejects({{"other", other}, {"app", owner + "#own<o::Point>();"}}, D::err_specialization_owner);
    rejects({{"other", other},
             {"app", owner + "type Alias=o::Point;specialize other "
                             "fn kind<><app::Alias>()->i32{return 0;}"}},
            D::err_specialization_owner);
    run(R"(
let size<T:auto>{let size:i32=0;}
fn1 put<T:auto>(n:i32){return meta::local{let size<><$T>{let size:i32=$n;}};}
#put<i8>(1);
#put<i16>(2);
fn main()->i32{return size<i8>+size<i16>+size<i32>-3;}
)");
    error(R"(
let size<T:auto>{let size:i32=0;}
fn1 put<T:auto>(n:i32){return meta::local{let size<><$T>{let size:i32=$n;}};}
#put<i8>(1);
#put<i8>(2);
)",
          D::err_generated_duplicate);
}

TEST(stage_supplied_family) {
    auto lib = std::string(R"(
pub fn number<L:auto,T:auto>()->i32{return 0;}
fn number<C:auto,Any:auto,T:auto><C<Any>,T>()->i32{return C<T>::number();}
pub fn hold<C:auto,Any:auto,T:auto>(list:C<Any>*,value:T)->i32{
    let other:C<T>=C<T>(value);
    return other.first()+list->first();
}
)");
    run_files({{"lib", lib}, {"app", R"(
import lib;
pub struct Lists<T:auto>{fn number()->i32{return as<i32>(size_of<T>());}}
pub struct Cell<T:auto>{let v:T;fn first(&self)->i32{return as<i32>(self.v);}}
fn main()->i32{
    let c:Cell<u8>=Cell<u8>(3);
    return lib::number<Lists<bool>,i32>()+lib::hold(&c,5i64)-12;
})"}});
}

// A name in front of :: is a module, also beside a local with that name.
TEST(stage_module_beside_local) {
    auto lib = std::string("pub struct Box<T:auto>{let mut v:T;}"
                           "pub fn read(b:Box<i32>*)->i32{return b->v;}");
    run_files({{"lib", lib}, {"app", R"(
import lib;
fn1 check(c:bool){return meta::local{if(!$c){return 1;}};}
fn same<T:auto>(a:T,b:T)->bool{return a==b;}
fn main()->i32{
    let lib:i32=1;
    let b:lib::Box<i32>=lib::Box<i32>(1);
    #check(lib::read(&b)==lib);
    #check(same(lib::read(&b),lib));
    let n:type_of(lib::read(&b))=lib;
    return n-lib;
})"}});
}

// The same for a local with the name of a type.
TEST(stage_type_beside_local) {
    run(R"(
enum Color:u8{red,green}
fn same<>(c:Color)->i32{return c==Color::green?1:0;}
fn main()->i32{let Color:i32=1;let c:i32=@same(Color::green);return c-Color;}
)");
}

// The length of an array is an expression behind every form of a type.
TEST(stage_array_lengths) {
    run_files({{"lib", "pub struct Point{let mut x:i32;}"
                       "pub struct Box<T:auto>{let mut v:T;}"},
               {"app", R"(
import lib;
extern "C" {
    typedef struct {int kind;} Info;
    static int numbers[3]={5,6,7};
}
let n:usize=2;
struct Ring<T:auto,N:usize>{let mut v:(T)[N*2];let mut f:(fn(T)->T)[N+1];}
type Row=(i32[2])[1+1];
fn size<T:auto>()->usize{return size_of<(T)[n+1]>()+size_of<c::Info[n*2]>();}
fn main()->i32{
    let mut a:c::Info[1+1];
    let b:(lib::Point)[1+1]=[lib::Point(3),lib::Point(4)];
    let c:(lib::Box<i32>)[n]=[lib::Box<i32>(1),lib::Box<i32>(2)];
    let i:usize=1;
    let p:i32* = &c::numbers[0];
    a[i].kind=(b)[i-1].x+(c::numbers)[i+1]+(p)[i*0]+(p+1)[i-1];
    if(a[i].kind!=21 || c[i].v!=2 || size_of<Row>()!=16){return 1;}
    return size<i8>()==19 && size_of<Ring<i8,2>>()==32?0:2;
})"}});
    error("extern \"C\" {typedef int Number;}\n"
          "fn main()->i32{let n:usize=3;let mut a:c::Number[n];return 0;}",
          D::err_array_length);
}

// A prepared body serves the next call, but never with an old value.
TEST(stage_prepared_bodies) {
    for (auto read :
         {"return counter;", "return id<counter>();", "return @now();",
          "if1(counter==1){return 1;}else{return 2;}", "if1(now()==1){return 1;}else{return 2;}",
          "let mut x:i8[as<usize>(counter)];return as<i32>(size_of<type_of(x)>());",
          "let c:Cell<counter>=Cell<counter>(0);return c.get();"})
        run(std::string(R"(
let1 mut counter:i32=1;
fn id<N:i32>()->i32{return N;}
struct Cell<N:i32>{let v:i32;fn get(&self)->i32{return N;}}
fn now<>()->i32{return counter;}
fn bump<>()->i32{counter+=1;return counter;}
fn read<>()->i32{)") +
            read +
            "}\nlet a:i32=@read();let b:i32=@bump();let c:i32=@read();"
            "fn main()->i32{return a*100+b*10+c-122;}");
    run(R"(
fn count<>()->i32{let1 mut n:i32=0;n+=1;return n;}
fn of<N:i32,T:auto>(x:T)->i32{
    if1(N==3){return 30;}else if1(is_basic<T>()){return as<i32>(size_of<T>());}
    return N;
}
let a:i32=@(count()+count()+of<3>(1)+of<4>(1)+of<4>(1u8)+of<3>(1)+of<4>(1));
fn main()->i32{return a-71;}
)");
}

// The permission of mut? follows the place and not its first word.
TEST(stage_receiver_places) {
    run(R"(
struct Grid<T:auto>{let mut v:T;fn at<>(&mut? self)->mut<self> T*{return &self.v;}}
fn kind(p:mut i32*)->i32{return 2;}
fn kind(p:i32*)->i32{return 1;}
struct Land{let mut open:Grid<i32>;let fixed:Grid<i32>;let mut more:Grid<i32>[2];
    fn write(&mut self)->i32{return kind(self.open.at())*10+kind(self.fixed.at());}
    fn read(&self)->i32{return kind(self.open.at());}
}
fn make()->Land{
    return Land(Grid<i32>(1),Grid<i32>(2),[Grid<i32>(3),Grid<i32>(4)]);
}
fn main()->i32{
    let mut own:Land=make();
    let land:mut Land* = &own;
    let seen:Land* = &own;
    let all:mut Land*[1]=[land];
    if(kind(land->open.at())!=2 || kind(seen->open.at())!=1){return 1;}
    if(kind(land->fixed.at())!=1 || kind(own.fixed.at())!=1){return 2;}
    if(kind((*land).open.at())!=2 || kind((*seen).open.at())!=1){return 3;}
    if(kind(land->more[1].at())!=2 || kind(seen->more[1].at())!=1){return 4;}
    if(kind(own.more[0].at())!=2 || kind(all[0]->open.at())!=2){return 5;}
    if(own.write()!=21 || seen->read()!=1 || *make().open.at()!=1){return 6;}
    *land->open.at()=7;
    *land->more[1].at()+=3;
    return own.open.v+own.more[1].v-14;
}
)");
    error(R"(
struct Grid<T:auto>{let mut v:T;fn at<>(&mut? self)->mut<self> T*{return &self.v;}}
struct Land{let fixed:Grid<i32>;}
fn f(land:mut Land*)->void{*land->fixed.at()=1;}
)",
          D::err_read_only);
}

TEST(stage_enum_substitution) {
    run(R"(
enum Form:u8{disc,box}
struct Shape{let form:Form;let n:i32;}
fn1 inner(name:meta::Name,form:Form){return meta::local{let $name:Form=$form;};}
fn1 outer(name:meta::Name){
    let form:Form=Form::box;
    return #inner(name,form);
}
fn1 table(){
    let mut list:meta::Code=meta::local{};
    for(let mut i:i32=0;i<3;i+=1){
        let form:Form=i==1?Form::disc:Form::box;
        list=meta::local{$list Shape($form,$i),};
    }
    return meta::local{let shapes:Shape[3]=[$list];};
}
#outer(.x);
#table();
fn main()->i32{
    return x==Form::box && shapes[0].form==Form::box && shapes[1].form==Form::disc &&
           shapes[2].n==2?0:1;
}
)");
}

// The prepared body of a helper serves every call. A message still has to
// point to the call that failed.
TEST(stage_failing_call) {
    auto lines = [](const std::string &text) {
        auto result = expand(text);
        CHECK(!result.succeeded() && result.diagnostics().back().id == D::err_user);
        std::vector<uint32_t> found;
        for (auto &note : result.diagnostics().back().notes)
            if (note.span)
                found.push_back(result.sources()[note.span.file].locate(note.span.begin).line);
        return found;
    };
    // The source starts on line 2, after the name of the module.
    auto small = std::string("fn small<>(n:i32)->i32{if(n>5){meta::error(\"large\");}return n;}\n");
    using Lines = std::vector<uint32_t>;
    CHECK(lines(small + "let a:i32=@small(1);\nlet b:i32=@small(9);\n") == Lines{4});
    CHECK(lines(small + "let a:i32=@small(9);\nlet b:i32=@small(1);\n") == Lines{3});
    CHECK(lines(small + "fn twice<>(n:i32)->i32{\nreturn small(n)+small(n*2);}\n"
                        "let a:i32=@twice(1);\nlet b:i32=@twice(4);\n") == Lines({4, 6}));
    // A generic method of a generic structure has two requests. The one for
    // the method comes first, and a compiler call only shows the failing one.
    auto box = small + "struct Box<T:auto>{let v:T;\n"
                       "fn call<U:auto>()->i32{return @small(9);}\n"
                       "fn run<U:auto>(n:i32)->i32{return small(n);}}\n";
    CHECK(lines(box + "fn f()->i32{return Box<i32>::call<u8>();}\n") == Lines({4, 6, 6}));
    CHECK(lines(box + "type B=Box<i32>;\nfn f()->i32{return B::call<u8>();}\n") ==
          Lines({4, 7, 6}));
    CHECK(lines(box + "let a:i32=@Box<i32>::run<u8>(1);\nlet b:i32=@Box<i32>::run<u8>(9);\n") ==
          Lines({5, 7}));
    // The same through a builder that inserts another one.
    auto text = std::string(R"(import std;
fn test<>(t:std::StringView)->void{if(t.size()>20){meta::error("long");}}
fn1 say(t:c8*){
test(meta::expr(t));
return meta::local{let _n:i32=0;};}
fn1 twice(t:c8*){
return meta::local{#say($t);};}
fn main()->i32{
#twice("a");
#twice("b");
#twice("this text is too long");
return 0;}
)");
    auto found = lines(text);
    auto has = [&](uint32_t line) {
        return std::find(found.begin(), found.end(), line) != found.end();
    };
    CHECK(has(5) && has(8) && has(12) && !has(10) && !has(11));
}

// A generic method without self belongs to a type. The type can have an angle
// list, be an alias or a binder, and come from another module.
TEST(stage_methods_of_types) {
    Huc1ExpandRequest request;
    request.root = "app.huc1";
    request.overlays["tool.huc1"] = R"(module tool;
pub struct Box<T:auto>{let v:T;
fn pair<A:auto,B:auto>(x:i32)->i32{return as<i32>(size_of<A>()+size_of<B>())+x;}}
pub struct Plain{let v:i32;
fn pair<A:auto,B:auto>(x:i32)->i32{return as<i32>(size_of<A>()+size_of<B>())+x;}}
struct Hidden{let v:i32;fn pair<A:auto,B:auto>(x:i32)->i32{return x;}}
pub type Same=Plain;
)";
    auto app = std::string(R"(module app;
import tool;
type Alias=tool::Box<i32>;
fn sum<T:auto>(a:T,b:i32)->i32{return as<i32>(a)+b;}
fn through<T:auto>()->i32{return sum(T::pair<u8,i16>(1),2)+sum(@T::pair<u8,i16>(1),2);}
fn main()->i32{
    let program:i32=sum(tool::Box<i32>::pair<u8,i16>(1),2)+sum(Alias::pair<u8,i16>(1),2)+
                    sum(tool::Plain::pair<u8,i16>(1),2)+sum(tool::Same::pair<u8,i16>(1),2);
    let compiler:i32=@sum(tool::Box<i32>::pair<u8,i16>(1),2)+@sum(Alias::pair<u8,i16>(1),2)+
                     @tool::Plain::pair<u8,i16>(3)+@tool::Same::pair<u8,i16>(3);
    return program==24&&compiler==24&&through<Alias>()==12&&through<tool::Plain>()==12?0:1;
}
)");
    request.overlays[request.root] = app;
    test::Program program(OptimizationLevel::O0);
    program.source(success(huc1_expand(request)));
    program.compile();
    CHECK(program.run().empty());

    request.overlays[request.root] =
        "module app;\nimport tool;\nfn f()->i32{return tool::Hidden::pair<u8,u8>(1);}\n";
    auto hidden = huc1_expand(request);
    CHECK(!hidden.succeeded() && hidden.diagnostics().back().id == D::err_private_name);
    CHECK(hidden.sources().text(hidden.diagnostics().back().span) == "Hidden");
}

// A path in front of a name is not repeated, also not when a type in the
// angle list has one of its own.
TEST(stage_shown_names) {
    Huc1ExpandRequest request;
    request.root = "app.huc1";
    request.overlays["tool.huc1"] = R"(module tool;
pub fn stop<T:auto>()->i32{meta::error("stop");}
pub struct Box<T:auto>{let v:T;fn get<U:auto>()->i32{return stop<U>();}}
)";
    request.overlays[request.root] = R"(module app;
import tool;
struct Mine{let v:i32;}
let a:i32=@tool::Box<Mine>::get<Mine>();
)";
    auto result = huc1_expand(request);
    CHECK(!result.succeeded());
    std::string all;
    for (auto &d : result.diagnostics())
        all += render(d, result.sources());
    CHECK(all.find("'tool::stop<app::Mine>'") != all.npos);
    CHECK(all.find("'tool::Box<app::Mine>::get<app::Mine>'") != all.npos);
}

// In front of '::' the name c is always C, whatever else has that name.
TEST(stage_c_beside_other_names) {
    for (auto text : {"fn c()->i32{return 3;}fn f()->i32{return c::abs(-3)-c();}",
                      "fn c<>()->i32{return 3;}fn f()->i32{return c::abs(-3)-c();}",
                      "fn c<T:auto>(x:T)->T{return x;}fn f()->i32{return c::abs(-3)-c(3);}",
                      "let1 c:i32=3;fn f()->i32{return c::abs(-3)-c;}",
                      "fn f<c:auto>(v:c)->c{return c::abs(-3)-v;}fn g()->i32{return f(3);}",
                      "fn f<c:i32>()->i32{return c::abs(-3)-c;}fn g()->i32{return f<3>();}"})
        success(expand(std::string("extern \"C\" { int abs(int); }\n") + text));
    run(R"(
extern "C" { int abs(int); }
struct Other {fn abs(v:i32)->i32{return 12;}}
fn get<c:auto>()->i32{return c::abs(-3);}
fn main()->i32{return get<Other>()-3;}
)");
    success(expand(R"(
extern "C" {int type_of(void); extern int flag;}
struct c {
    fn flag(v:i32)->i32{return v;}
    fn flag(v:bool)->i32{return 0;}
}
fn pick<T:auto>(a:T,b:T)->T{return a;}
fn f()->bool{return pick(c::flag<3,c::flag>c::type_of());}
)"));
}

// An empty question about a type has no answer, and must not ask itself again.
TEST(stage_empty_type_query) {
    for (auto type :
         {"size_of<type_of()>()", "size_of<type_of()*>()", "size_of<u8[size_of<type_of()>()]>()"})
        for (auto mark : {"", "@"})
            error(std::string("let n:usize=") + mark + type + ";", D::err_expected);
}

// Only literals decide the type of these expressions, whatever decides their
// value. So they take the type that the other arguments or an overload give.
TEST(stage_literal_expressions) {
    const std::string tools = R"(
fn same<T:auto>(a:T,b:T)->T{return a<b?b:a;}
fn pick(x:u8)->u8{return x;}
fn pick(x:f32)->f32{return x;}
fn pick(x:u16,y:u16)->u16{return x;}
fn pick(x:u8,y:f32)->f32{return y;}
)";
    auto use = [&](std::string call, std::string type) {
        return tools + "fn f(x:f32,n:u8,yes:bool)->void{let r:" + type + "=" + call + ";}";
    };
    for (auto &[call, type] : {
             std::pair{"same((0.5),x)", "f32"},
             std::pair{"same(1.0+0.5,x)", "f32"},
             std::pair{"same(x,yes?0.0:0.2)", "f32"},
             std::pair{"same(-(yes?0.5:1.0)*2.0,x)", "f32"},
             std::pair{"same(1<<n,n)", "u8"},
             std::pair{"same(1<<3|1,n)", "u8"},
             std::pair{"same(yes?1:yes?2:3,n)", "u8"},
             std::pair{"same(n>3&&yes?1:2,n)", "u8"},
             std::pair{"same(yes?1:2,3)", "i32"},
             std::pair{"pick(yes?1:2)", "u8"},
             std::pair{"pick(yes?0.5:1.5)", "f32"},
             std::pair{"pick(yes?1:300,1)", "u16"},
             std::pair{"pick(200<<n)", "u8"},
             std::pair{"pick((1<<n)+255)", "u8"},
             std::pair{"pick(1/((1<<n)-1))", "u8"},
         })
        success(expand(use(call, type)));
    for (auto &[call, id] : {
             std::pair{"same(1<<9,n)", D::err_literal_range},
             std::pair{"same(yes?1:300,n)", D::err_literal_range},
             std::pair{"same(yes?n:1,x)", D::err_binder_deduction},
             std::pair{"pick(yes?1:300)", D::err_no_match},
             std::pair{"pick(1<2)", D::err_no_match},
         })
        error(use(call, "auto"), id);
}

// The reason of a message names a generic type as the program writes it.
TEST(stage_names_in_reasons) {
    auto result = expand("struct Box<T:auto>{let mut n:i32;fn init(&mut self):n=1{}}"
                         "let mut kept:Box<u8>;");
    CHECK(result.diagnostics().back().id == D::err_global_startup);
    CHECK(result.diagnostics().back().message().find("'sample::Box<u8>'") != std::string::npos);
}

// A message names what the program contains, and not what HUC1 made of it.
TEST(stage_written_names) {
    auto check = [](std::string text, D id, std::string wanted) {
        auto result = expand(text);
        CHECK(result.diagnostics().back().id == id);
        CHECK(result.diagnostics().back().message().find(wanted) != std::string::npos);
    };
    const std::string item = "struct Item{let mut n:i32;}";
    check(item + "fn f()->void{#tools::make(3);}", D::err_module_hidden, "'tools'");
    check(item + "fn f()->void{#Item::make(3);}", D::err_builder_call, "no such builder");
    for (std::string body : {"struct S{fn grow(&mut self){}}", "struct S{fn drop(&mut self){}}",
                             "struct S<T:auto>{fn size(&self){}}fn f(s:S<u8>*)->void{s->size();}"})
        check(body, D::err_expected, "'->' and a result type before '{'");
}

// The indentation shows which bracket is really open.
TEST(stage_unclosed_brackets) {
    for (auto &[body, open, close] : {
             std::tuple{"{\n    if (x>1) {\n        x;\n    x;\n}\n", 3u, 6u},
             std::tuple{"{\n    for (;;) {\n        if (x>1) {\n            x;\n    }\n}\n", 4u,
                        6u},
             std::tuple{"{\n    g(x, [1, 2);\n", 3u, 3u},
             std::tuple{"{\n    x;\n", 2u, 0u},
         }) {
        auto result = expand("fn f<>(x:i32)->void " + std::string(body));
        auto &failure = result.diagnostics().back();
        auto line = [&](Span s) { return result.sources()[s.file].locate(s.begin).line; };
        CHECK(failure.id == D::err_deferred_delimiter);
        CHECK(failure.notes.size() == (close ? 2 : 1) && line(failure.notes[0].span) == open);
        CHECK(!close || line(failure.notes[1].span) == close);
    }
}

// The declaration that keeps a place from being written.
TEST(stage_read_only_causes) {
    const std::string parts = "struct Item{let mut n:i32;let id:i32;let mut next:Item*;}\n";
    for (auto &[body, cause] : {
             std::pair{"fn f()->void{let x:i32=1;x+=1;}", "'x'"},
             std::pair{"fn f(p:Item*)->void{p->n=1;}", "'p'"},
             std::pair{"fn f(mut p:Item*)->void{(*p).n=1;}", "'p'"},
             std::pair{"fn f(p:mut Item*)->void{p->id=1;}", "'id'"},
             std::pair{"fn f(p:mut Item*)->void{p->next->n=1;}", "'next'"},
             std::pair{"fn f(all:Item[3]*)->void{(*all)[1].n=1;}", "'all'"},
         }) {
        auto result = expand(parts + body);
        auto &failure = result.diagnostics().back();
        CHECK(failure.id == D::err_read_only && failure.notes.size() == 1);
        CHECK(failure.notes[0].message().find(cause) != std::string::npos);
    }
}

// A binder that cannot be deduced, and what the operands say about it.
TEST(stage_failed_deductions) {
    const std::string tools = R"(
struct Box<T:auto>{let mut x:T;}
fn same<T:auto>(a:T,b:T)->void{}
fn open<T:auto>(box:mut Box<T>*)->void{}
fn size<T:auto,N:usize>(a:T[N]*,b:T[N]*)->void{}
fn1 pair<T:auto>(a:T,b:T){return meta::local{};}
fn look(x:i32)->void{}
)";
    auto check = [&](std::string call, D id, std::vector<std::string> wanted) {
        auto result = expand(tools +
                             "fn f(x:i32,y:f32,b:Box<u8>*)->void{let p:i32[2]=[1,2];"
                             "let q:i32[3]=[1,2,3];" +
                             call + ";}");
        auto &failure = result.diagnostics().back();
        CHECK(failure.id == id && failure.notes.size() + 1 == wanted.size());
        CHECK(failure.message().find(wanted[0]) != std::string::npos);
        for (size_t i = 1; i < wanted.size(); ++i)
            CHECK(failure.notes[i - 1].message().find(wanted[i]) != std::string::npos);
    };
    auto failed = D::err_binder_deduction;
    check("same(x,y)", failed,
          {"deduce 'T'", "'i32' comes from here", "'f32' comes from here", "'same' was"});
    check("#pair(y,x)", failed,
          {"deduce 'T'", "'f32' comes from here", "'i32' comes from here", "'pair' was"});
    check("size(&p,&q)", failed,
          {"deduce 'N'", "'2u64' comes from here", "'3u64' comes from here", "'size' was"});
    check("open(b)", failed,
          {"deduce 'T'", "'Box<u8>*' does not have the form 'mut Box<T>*'", "'open' was"});
    check("#look(x)", D::err_builder_call, {"it is a function"});
    check("#luck(x)", D::err_builder_call, {"no such builder is visible"});
}

// The first part that keeps a structure from having a default.
TEST(stage_missing_defaults) {
    const std::string parts = R"(
struct Own{let x:i32;fn init(&mut self,x:i32):x=x{}}
struct Fixed{let mut a:i32;let x:i32;}
enum Mood:u8{calm=1,angry=2}
struct Felt{let mut mood:Mood;}
struct [virtual] Base{let x:i32;fn init(&mut self,x:i32):x=x{}}
struct Child:Base{let mut y:i32;}
struct Inner{let mut n:u32;}
struct [pack(1)] Tight{let mut a:u8;let mut inner:Inner[2];}
struct Outer{let [noinit] mut free:i32;let mut all:Fixed[3];}
)";
    for (auto &[type, reason] : {
             std::pair{"Own", "'Own' has no usable 'init' because its own inits take arguments"},
             std::pair{"Fixed", "field 'x' of type 'i32' is fixed and has no initializer"},
             std::pair{"Felt", "field 'mood' of type 'Mood' has no name for zero"},
             std::pair{"Child", "its base 'Base' has no default"},
             std::pair{"Tight", "field 'inner' of type 'Inner[2]' is under-aligned"},
             std::pair{"Outer", "field 'all' of type 'Fixed[3]' has no default"},
         }) {
        auto result = expand(parts + "fn f()->void{let mut value:" + type + ";}");
        auto &failure = result.diagnostics().back();
        CHECK(failure.id == D::err_missing_init && failure.notes.size() == 1);
        CHECK(failure.notes[0].message().find(reason) != std::string::npos);
    }
}

// Every candidate tells why it does not fit, and the message leads back to the request.
TEST(stage_rejected_overloads) {
    const std::string start = R"(
struct Box<T:auto>{let x:T;}
fn pick(x:u8)->u8{return x;}
fn pick(x:f32,y:f32)->f32{return x;}
fn show<T:auto>(x:T)->void{pick(Box<T>(x));}
)";
    auto check = [&](const std::string &text, D id, std::vector<std::string> wanted) {
        auto result = expand(text);
        CHECK(result.diagnostics().size() == 1 && result.diagnostics().back().id == id);
        std::vector<std::string> said{result.diagnostics().back().message()};
        for (auto &note : result.diagnostics().back().notes)
            said.push_back(note.message());
        for (auto &line : wanted)
            CHECK(std::any_of(said.begin(), said.end(),
                              [&](auto &text) { return text.find(line) != text.npos; }));
        CHECK(said.size() == wanted.size());
    };
    check(start + "fn f()->void{show(true);}", D::err_no_match,
          {"no matching overload for 'pick(sample::Box<bool>(x))'",
           "'fn(u8) -> u8' cannot take 'sample::Box<bool>(x)' of type 'sample::Box<bool>' as "
           "argument 1 of "
           "type 'u8'",
           "'fn(f32, f32) -> f32' expects 2 arguments", "request for show"});
    check("fn f<T:auto>(x:T)->T{return g(x);}fn g(x:i32)->i32{return x;}"
          "fn g(x:f32)->f32{return x;}fn h()->void{f(1);}",
          D::err_no_match,
          {"no matching overload for 'g(x)'", "'g' is declared later", "'g' is declared later",
           "request for f"});
    const std::string both = "fn g(x:u8,y:i32)->void{}fn g(x:i32,y:u8)->void{}"
                             "fn g(x:bool,y:bool)->void{}fn f()->void{g(";
    check(
        both + "1,1);}", D::err_ambiguous_call,
        {"'g' is ambiguous", "'fn(u8, i32) -> void' is viable", "'fn(i32, u8) -> void' is viable"});
    check(both + "0.5,1);}", D::err_no_match,
          {"'g(0.5, 1)'", "cannot take '0.5' as argument 1 of type 'u8'",
           "cannot take '0.5' as argument 1 of type 'i32'",
           "cannot take '0.5' as argument 1 of type 'bool'"});
}
} // namespace

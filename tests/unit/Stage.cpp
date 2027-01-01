#include "driver/Command.h"
#include "huc/huc1/Compiler.h"
#include "support/Programs.h"
#include "llvm/Support/JSON.h"
#include <algorithm>
#include <future>
#include <set>

namespace {
using namespace huc;
namespace fs = std::filesystem;

void valid(const Huc1ExpandResult &s) {
    std::string messages;
    for (auto &d : s.diagnostics())
        messages += render(d, s.sources());
    if (!s.succeeded())
        throw std::runtime_error(messages);
    CHECK(s.generated() && s.generated()->succeeded());
}

Huc1ExpandRequest source(std::string text) {
    Huc1ExpandRequest r;
    r.root = "demo.huc1";
    r.overlays[r.root] = std::move(text);
    return r;
}

TEST(stage_driver) {
    test::Directory tmp;
    auto input = tmp.path / "entry.huc1";
    fs::copy_file(HUC_TEST_ROOT "/tests/stage/scalar.huc1", input);
    std::ostringstream output, errors;
    auto invoke = [&](std::vector<std::string> cmd) {
        if (driver::run(cmd, output, errors) != 0)
            throw std::runtime_error(errors.str());
    };
    for (auto level : {"-O0", "-O2"}) {
        auto out = tmp.path / level;
        invoke({"build", input.string(), level, "--out-dir", out.string()});
        auto text = out / "huc0/game/demo.huc0";
        CHECK(test::read(text) == test::read(HUC_TEST_ROOT "/tests/stage/scalar.expected"));
        auto record = text.string() + ".deps.json";
        CHECK(fs::is_regular_file(record));
        auto json = llvm::json::parse(test::read(text.string() + ".map"));
        CHECK(json && json->getAsObject()->getArray("ranges"));
        invoke({"check", text.string(), "--dep-record", record, level});
        auto execution = driver::execute({(out / "bin/entry").string()});
        test::success(execution);
        CHECK(execution.message == "computed 9, dynamic 8\n");
        auto rerun = out / "recheck";
        invoke(
            {"build", text.string(), level, "--out-dir", rerun.string(), "--dep-record", record});
        auto independent = driver::execute({(rerun / "bin/demo").string()});
        test::success(independent);
        CHECK(independent.message == execution.message);
    }
    invoke({"stage", input.string(), "--out-dir", tmp.path.string(), "--no-source-map"});
    CHECK(fs::is_regular_file(tmp.path / "game/demo.huc0"));
    CHECK(!fs::exists(tmp.path / "game/demo.huc0.map"));
}

TEST(stage_editor) {
    auto r = source(R"(module demo;
let1 count:i32=5;
fn twice(value:i32)->i32 {let local:i32=value+value;return local;}
fn main()->i32 {
    let runtime_only:i32=1;
    let n:auto=@twice(count);
    return n-runtime_only;
}
)");
    r.revision = 17;
    bool variable = false, global = false, printed = false, frame = false;
    r.observe = [&](const StageStop &stop) {
        for (auto &v : stop.globals)
            global |= v.name == "demo::count" && v.value == "5";
        for (auto &f : stop.frames) {
            if (f.kind == CompilerFrame::Kind::Evaluation && f.name == "demo::twice")
                frame = true;
            for (auto &v : f.variables) {
                CHECK(v.name != "runtime_only");
                if (v.name == "local" && v.value == "10")
                    variable = true;
            }
        }
        if (stop.kind == StageStop::Kind::Print && !stop.printed.empty())
            printed = true;
    };
    auto s = huc1_expand(r);
    valid(s);
    CHECK(global && frame && variable && printed);
    CHECK(s.revision() == 17 && s.globals().size() == 1 && s.artifacts().empty());
    auto file = s.sources().find(r.root).value();
    auto declaration = r.overlays.at(r.root).find("runtime_only");
    auto use = r.overlays.at(r.root).rfind("runtime_only");
    CHECK(s.references(file, use).size() == 2);
    auto syms = s.symbols_at(file, use);
    CHECK(syms.size() == 1 && syms.front().declaration.begin == declaration);
    auto sites = s.expansions_at(file, use);
    CHECK(!sites.empty());
    auto offset = s.output().rfind("runtime_only");
    auto origin = s.origin_at(offset);
    CHECK(origin && origin->source.begin == use);
    auto worker = std::async(std::launch::async, [=] { return s.references(file, use); });
    r.overlays[r.root] = "module changed;";
    CHECK(worker.get() == s.references(file, use));
    CHECK(s.sources().text(syms.front().declaration) == "runtime_only");
}

TEST(stage_imports) {
    auto r = source("");
    r.overlays["base.huc1"] =
        "module base; pub let1 mut n:i32=3; pub fn add(x:i32)->i32{return x+1;}";
    r.overlays["a.huc1"] = "module a; import base; base::n=5;";
    r.overlays["b.huc1"] = "module b; import base; base::n=7;";
    for (auto [imports, expect] : {std::pair{"import base as lib; import a; import b;", 7},
                                   std::pair{"import base as lib; import b; import a;", 5},
                                   std::pair{"import a; import b; import base as lib;", 3}}) {
        r.overlays[r.root] =
            std::string("module demo;") + imports + "fn main()->i32{return lib::add(lib::n);}";
        auto result = huc1_expand(r);
        valid(result);
        CHECK(result.dependencies().modules.size() == 4);
        CHECK(result.globals().size() == 1);
        CHECK(result.globals()[0].value == std::to_string(expect));
        CHECK(result.output().find("base::add(" + std::to_string(expect) + ")") !=
              std::string::npos);
    }
}

TEST(stage_discarded_results) {
    auto r = source(R"(module demo;
fn1 compare(x:i32) {
    let mut k:i32=0;
    k==2;
    if(false){k+3;}
    return meta::local{ $x == 3; t+=1; };
}
fn main()->i32{
    let mut t:i32=0;
    if1(false){t+2;}
    for1(let1 mut i:i32=0;i<3;i+=1){#compare(t);}
    return t-3;
}
)");
    auto result = huc1_expand(r);
    valid(result);
    CHECK(result.diagnostics().size() == 6);
    auto &text = r.overlays.at(r.root);
    std::multiset<unsigned> positions;
    for (auto &d : result.diagnostics()) {
        CHECK(d.id == D::warn_discarded_value && !d.notes.empty());
        CHECK(result.sources().text(d.span) == "==");
        positions.insert(d.span.begin);
    }
    CHECK(positions.count(text.find("==")) == 3 && positions.count(text.rfind("==")) == 3);
    CHECK(result.generated()->diagnostics().size() == 3);
    test::Program app(OptimizationLevel::O0);
    app.source(std::string(result.output()));
    app.compile();
    CHECK(app.run().empty());
    test::Directory dir;
    r.output_directory = dir.path;
    r.warnings.as_errors = true;
    auto strict = huc1_expand(r);
    CHECK(!strict.succeeded() && strict.artifacts().empty() && strict.diagnostics().size() == 6);
    for (auto &d : strict.diagnostics())
        CHECK(d.promoted);
    r.warnings.overrides["warn-discarded-value"] = false;
    auto quiet = huc1_expand(r);
    valid(quiet);
    CHECK(quiet.diagnostics().empty() && result.output() == quiet.output());
}

TEST(stage_warning_per_body) {
    auto s = huc1_expand(source(R"(module demo;
fn helper<T:auto>(n:T)->i32 { n+1; return 0; }
fn main()->i32 { return @helper(1i32)+helper(1i32)+helper(1u8); }
)"));
    valid(s);
    // One compiler body, then the two printed specializations.
    CHECK(s.diagnostics().size() == 3 && s.generated()->diagnostics().size() == 2);
    for (auto &d : s.diagnostics())
        CHECK(d.id == D::warn_discarded_value && s.sources().text(d.span) == "+");
}

TEST(stage_ended_storage) {
    auto r = source(R"(module demo;
fn read<T:auto>(n:T)->T{
    let mut p:T* = null;
    { let x:T=n; p=&x; }
    return *p;
}
fn main()->i32{return @read(1);}
)");
    auto result = huc1_expand(r);
    CHECK(!result.succeeded() && result.diagnostics().size() == 1);
    auto &d = result.diagnostics().front();
    CHECK(d.id == D::err_empty_slot && result.sources().text(d.span) == "*p");
    CHECK(!d.notes.empty() && d.notes.front().id == D::note_ended);
    CHECK(result.sources().text(d.notes.front().span) == "}");
}
TEST(stage_control) {
    auto r = source(R"(module demo;
let1 mut sum:i32=0;
for1(let1 mut i:i32=0;i<4;i+=1){sum+=i;}
fn main()->i32 {
    let mut n:i32=0;
    if1(sum==6) {
        for1(let1 mut i:i32=1;i<4;i+=1) { n+=i; }
    } else { invalid => ?! }
    return n-sum;
})");
    auto s = huc1_expand(r);
    valid(s);
    CHECK(s.output().find("n += 1i32;") != std::string::npos);
    auto file = s.sources().find(r.root).value();
    auto offset = r.overlays.at(r.root).find("n+=i;");
    std::set<OriginId> origins;
    for (auto &range : s.expansions_at(file, offset))
        if (range.source.begin == offset && range.origin)
            origins.insert(range.origin);
    CHECK(origins.size() == 3);
}

TEST(stage_records) {
    auto s = huc1_expand(source(R"(module demo;
struct Point {
  let x:i32; let y:i32;
  fn sum(&self)->i32 {return self.x+self.y;}
}
fn main()->i32 {
 let p:auto=Point(2,4);
 let xs:u8[auto]=[10,20,30];
 let q: auto* = &p;
 let y:type_of(p.x) = q->sum();
 return is_basic<Point>() && y==6 && xs[1]==20 ? 0 : 1;
})"));
    valid(s);
    CHECK(s.output().find("// generated") != std::string::npos);
    CHECK(s.output().find("impl Point {") != std::string::npos);
    CHECK(s.output().find("u8[3]") != std::string::npos);
    for (auto word : {"auto", "type_of", "is_basic"})
        CHECK(s.output().find(word) == std::string::npos);
}

TEST(stage_error_positions) {
    test::Directory tmp;
    auto r = source("module demo;\nfn main()->i32{return missing;}\n");
    r.output_directory = tmp.path;
    std::ofstream(tmp.path / "demo.huc0") << "previous";
    auto s = huc1_expand(r);
    CHECK(!s.succeeded() && s.artifacts().empty());
    CHECK(s.diagnostics().front().id == D::err_unknown_name);
    CHECK(s.sources().text(s.diagnostics().front().span) == "missing");
    CHECK(test::read(tmp.path / "demo.huc0") == "previous");
    std::stop_source cancel;
    r.cancellation = cancel.get_token();
    r.overlays[r.root] = "module demo;fn main()->i32{return 0;}";
    r.observe = [&](auto &stop) {
        if (stop.kind == StageStop::Kind::Print)
            cancel.request_stop();
    };
    auto cancelled = huc1_expand(r);
    CHECK(cancelled.cancelled() && !cancelled.succeeded());
    CHECK(test::read(tmp.path / "demo.huc0") == "previous");
}
TEST(stage_late_error_snapshot) {
    test::Directory tmp;
    auto r = source("module demo;let1 count:i32=41+1;fn incomplete()->i32{}");
    r.revision = 38;
    r.output_directory = tmp.path;
    std::ofstream(tmp.path / "demo.huc0") << "previous";
    uint64_t last = 0;
    bool printed = false, reported = false;
    r.observe = [&](const StageStop &stop) {
        CHECK(stop.sequence > last);
        last = stop.sequence;
        if (stop.kind == StageStop::Kind::Print)
            printed = true;
        if (stop.kind != StageStop::Kind::Error)
            return;
        CHECK(printed && !reported && stop.site);
        CHECK(stop.state.revision == 38 && stop.state.module == "demo");
        CHECK(stop.frames.empty() && stop.state.pending.empty());
        CHECK(stop.globals.size() == 1 && stop.globals.front().bits == 42);
        CHECK(!stop.ranges.empty() && stop.printed.find("incomplete") != std::string::npos);
        CHECK(stop.sources.find(r.root) == stop.site.file);
        reported = true;
    };
    auto result = huc1_expand(r);
    CHECK(reported && !result.succeeded() && result.generated());
    CHECK(result.diagnostics().back().id == D::err_fallthrough);
    CHECK(result.artifacts().empty() && test::read(tmp.path / "demo.huc0") == "previous");
}

TEST(stage_watch_values) {
    auto r = source(R"(module demo;
struct Options { let count:i32;let flags:bool[3]; }
let1 config:Options=Options(7,[true,false,true]);
fn visit<T:auto>(n:T)->T{if(n==0){return n;}return visit<T>(n-1)+1;}
fn main()->i32{let only_in_program:i32=3;return visit(1)+@visit(3)-4;}
)");
    r.revision = 42;
    uint64_t previous = 0;
    std::set<CompilerFrameId> calls;
    std::optional<CompilerVariable> snapshot;
    bool pending = false, stopped = false, binder = false;
    r.observe = [&](const StageStop &s) {
        CHECK(s.sequence > previous);
        previous = s.sequence;
        CHECK(s.state.revision == 42);
        pending |= !s.state.pending.empty();
        if (s.kind == StageStop::Kind::Print) {
            CHECK(!s.printed.empty() && !s.ranges.empty());
            stopped = true;
        }
        for (auto &g : s.globals)
            if (g.name == "demo::config" && g.child_count == 2)
                snapshot = g;
        for (auto &f : s.frames) {
            CHECK(f.id && f.definition);
            if (f.kind == CompilerFrame::Kind::Evaluation && f.name.find("visit") != f.name.npos)
                calls.insert(f.id);
            for (auto &v : f.variables) {
                CHECK(v.name != "only_in_program");
                binder |=
                    v.name == "T" && v.kind == CompilerVariable::Kind::Type && v.value == "i32";
            }
        }
    };
    auto result = huc1_expand(r);
    valid(result);
    CHECK(stopped && pending && binder && calls.size() == 4 && snapshot);
    auto count = snapshot->child(0), flags = snapshot->child(1);
    CHECK(count && count->name == "count" && count->bits == 7);
    CHECK(flags && flags->child_count == 3 && flags->child(1)->value == "false");
    CHECK(!snapshot->child(2) && !flags->child(3));
    CHECK(result.globals().front().child(1)->child(2)->value == "true");
}
TEST(stage_queries) {
    auto r = source(R"(module demo;
struct Box<T:auto>{ let n:T; fn get(&self)->T{return self.n;} }
fn1 bind(v:i32){
    let k:i32=3;
    return meta::local { let result:i32=$v+$k; };
}
let1 seed:i32=4;
fn main()->i32{
    let b:Box<i32>=Box<i32>(seed);
    #bind(b.get());
    return result-7;
}
)");
    auto s = huc1_expand(r);
    valid(s);
    auto f = s.sources().find(r.root).value();
    auto &text = r.overlays.at(r.root);
    auto count = [&](std::string_view name, size_t pos, size_t n) {
        auto refs = s.references(f, pos);
        CHECK(refs.size() == n);
        for (auto ref : refs)
            CHECK(s.sources().text(ref) == name);
    };
    count("Box", text.find("Box<i32>"), 3);
    count("get", text.find("get()"), 2);
    count("v", text.find("$v") + 1, 2);
    count("k", text.find("$k") + 1, 2);
    count("seed", text.rfind("seed"), 2);
    auto syms = s.symbols_at(f, text.find("get()"));
    CHECK(!syms.empty() && syms.front().qualified.find("__huc_") == std::string::npos);
    auto types = s.types_at(f, text.find("$k") + 1);
    CHECK(std::find(types.begin(), types.end(), "i32") != types.end());
    CHECK(!s.layouts_at(f, text.find("Box<i32>")).empty());
    CHECK(!s.control_flow_at(f, text.find("return result")).empty());
    CHECK(!s.stage_symbols_at(f, text.find("$v") + 1).empty());
    text.insert(text.find("return result"), "let z:i32=b.\n    ");
    auto edit = huc1_expand(r);
    CHECK(!edit.succeeded());
    CHECK(edit.references(f, text.rfind("seed")).size() == 2);
    CHECK(!edit.symbols_at(f, text.rfind("seed")).empty());
}
TEST(stage_exit_position) {
    for (auto name : {"empty", "cleanup"}) {
        auto code = test::read(std::filesystem::path(HUC_TEST_ROOT "/tests/negative") /
                               (std::string(name) + ".huc0"));
        auto s = huc1_expand(source(code));
        CHECK(!s.succeeded() && s.diagnostics().front().id == D::err_empty_slot);
        CHECK(s.sources().text(s.diagnostics().front().span) == "}");
    }
}
TEST(stage_projected_writes) {
    auto r = source(R"(module demo;
struct Pair{let mut a:i32;let mut b:i32[2];}
fn update(p:mut Pair*)->void{p->b[1]=9;}
fn work<>()->i32{let mut p:Pair;p.b[1]=2;update(&p);return p.b[1];}
fn main()->i32{return @work()-9;})");
    std::set<uint64_t> values;
    r.observe = [&](const StageStop &s) {
        if (s.kind != StageStop::Kind::Assign)
            return;
        for (auto &frame : s.frames) {
            CHECK(frame.name.find("__huc_") == std::string::npos);
            for (auto &v : frame.variables)
                if (v.name == "p" && v.child_count == 2) {
                    auto field = v.child(1);
                    if (!field || field->child_count != 2)
                        continue;
                    if (auto element = field->child(1); element && element->bits)
                        values.insert(*element->bits);
                }
        }
    };
    auto result = huc1_expand(r);
    valid(result);
    CHECK(values.contains(2) && values.contains(9));
}

TEST(stage_references_across_instances) {
    auto r = source(R"(module demo;
struct Box<T:auto>{let value:T;fn get(&self)->T{return self.value;}}
fn main()->i32{
    let left:Box<i32>=Box<i32>(20);
    let right:Box<u8>=Box<u8>(22);
    return left.get()+as<i32>(right.get())-42;
})");
    auto s = huc1_expand(r);
    valid(s);
    auto f = s.sources().find(r.root).value();
    auto &text = r.overlays.at(r.root);
    auto refs = s.references(f, text.find("get("));
    CHECK(refs.size() == 3);
    CHECK(s.references(f, text.find("left.get") + 5) == refs);
    CHECK(s.references(f, text.find("right.get") + 6) == refs);
    auto layouts = s.layouts_at(f, text.find("Box<"));
    CHECK(layouts.size() == 2);
    for (auto &l : layouts)
        CHECK(l.kind == TypeLayout::Kind::Structure);
}
TEST(stage_builder_c_type_identity) {
    auto r = source(R"(module demo;
import lib;
extern "C" {struct pair {int a; int b;};}
fn main()->i32{
    let mut p:c::struct_pair;
    p.a=15;
    p.b=27;
    #lib::sum(p, .answer);
    return answer-42;
}
)");
    r.overlays["lib.huc1"] = R"(module lib;
pub fn1 sum<T:auto>(x:T,name:meta::Name){
    return meta::local{let temp:$T=$x;let $name:i32=temp.a+temp.b;};
}
)";
    auto staged = huc1_expand(r);
    valid(staged);
    test::Program app(OptimizationLevel::O0);
    app.source(std::string(staged.output()));
    app.compile();
    CHECK(app.run().empty());
}

TEST(stage_inferred_c_types_keep_identity) {
    auto r = source(R"(module demo;
import mid;
extern "C" {
    struct inner { int a; int b; int c; };
    struct pair { char z; struct inner value; };
}
fn main()->i32{
    let mut p:c::struct_pair;
    p.value.a=42;
    return mid::through(&p)==12?0:1;
}
)");
    r.overlays["mid.huc1"] = R"(module mid;
import lib;
pub fn through<T:auto>(p:T*)->usize{return lib::bytes_of(p);}
)";
    auto header = R"(module lib;
extern "C" { struct inner { char x; }; }
fn bytes<U:auto>()->usize{return size_of<U>();}
fn inferred<U:auto>(p:U*)->usize{return size_of<U>();}
pub fn bytes_of<T:auto>(p:T*)->usize{
)";
    for (auto expression :
         {"return size_of<type_of(p->value)>();", "return bytes<type_of(p->value)>();",
          "let x:auto=p[0].value;return inferred(&x);",
          "let x:type_of(p->value)=p->value;return size_of<type_of(x)>();"}) {
        r.overlays["lib.huc1"] = std::string(header) + expression + "}";
        auto s = huc1_expand(r);
        valid(s);
        test::Program app(OptimizationLevel::O0);
        app.source(std::string(s.output()));
        app.compile();
        CHECK(app.run().empty());
    }
}

TEST(stage_nested_builder_values) {
    auto s = huc1_expand(source(R"(module demo;
let1 mut count:i32=3;
fn1 save(x:i32){return meta::local {let n:i32=$x;};}
fn1 add<N:i32>(previous:meta::Code){return meta::local {$previous result+=$N;};}
fn1 choose(){
    let adjustment:i32=2;
    count+=1;
    return #save(count+adjustment);
}
fn1 sum(){
    let mut code:meta::Code=meta::local {let mut result:i32=0;};
    for1(let1 mut i:i32=0;i<4;i+=1){code=#add<i>(code);}
    return code;
}
fn main()->i32{#choose();#sum();return n==6 && result==6?0:1;}
)"));
    valid(s);
    test::Program app(OptimizationLevel::O0);
    app.source(std::string(s.output()));
    app.compile();
    CHECK(app.run().empty());
}
TEST(stage_compiler_result_object) {
    auto s = huc1_expand(source(R"(module demo;
import std;
fn make<>()->std::String{
    let [result] mut text:std::String;
    text.append(std::StringView("total "));
    text.append_number(42);
    return text;
}
fn matches<>()->bool{
    let output:std::String=make();
    return output.view().equals(std::StringView("total 42"));
}
fn main()->i32{return @matches()?0:1;}
)"));
    valid(s);
    CHECK(s.output().find("true ? 0 : 1") != std::string_view::npos);
    CHECK(s.output().find("String") == std::string_view::npos);
}
TEST(stage_pointer_array_lengths) {
    auto s = huc1_expand(source(R"(module demo;
struct A{let n:i32;}
struct B{let x:i32;fn n<T:auto>(&self)->T{return as<T>(self.x);}}
fn both<T:auto>(a:T,b:T)->bool{return a==b;}
fn f<N:usize>(a:A, v:i32)->i32{
    let mut p:i32*[N+1];
    let mut q:(i32*)[N*2];
    p[N]=&v;
    q[0]=p[N];
    return both(a.n<v,v>1)?*q[0]:0;
}
fn main()->i32{return f<2>(A(2),42)-42;}
)"));
    valid(s);
    test::Program app(OptimizationLevel::O0);
    app.source(std::string(s.output()));
    app.compile();
    CHECK(app.run().empty());
}
TEST(stage_c_callback_origin) {
    auto r = source(R"(module demo;
import lib;
extern "C" {static int plus_one(int x){return x+1;}}
fn main()->i32{
    #lib::place<c::plus_one>();
    return @lib::exists<c::plus_one>() && result==42?0:1;
}
)");
    r.overlays["lib.huc1"] = R"(module lib;
pub fn exists<F:auto>()->bool{return F!=null;}
pub fn1 place<F:auto>(){return meta::local{let result:i32=$F(41);};}
pub fn apply<F:auto>(x:i32)->i32{return F(x);}
pub fn insert<F:auto>(x:i32)->i32{#meta::local {return $F(x);}}
)";
    auto s = huc1_expand(r);
    valid(s);
    test::Program app(OptimizationLevel::O0);
    app.source(std::string(s.output()));
    app.compile();
    CHECK(app.run().empty());
    for (auto use : {"apply", "insert"}) {
        r.overlays[r.root] = std::string(R"(module demo;import lib;
extern "C" {static int plus_one(int x){return x+1;}}
fn main()->i32{return lib::)") +
                             use + "<c::plus_one>(41);}";
        auto invalid = huc1_expand(r);
        CHECK(!invalid.succeeded());
        CHECK(invalid.diagnostics().front().id == D::err_foreign_context);
    }
}
} // namespace

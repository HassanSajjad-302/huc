#include "support/Programs.h"
#include <array>
#include <atomic>
#include <thread>

using namespace huc;
TEST(analysis_overlay_revision) {
    AnalysisRequest r{.root = "app.huc0"};
    std::string data =
        "module app; fn f() -> i32; fn g() -> i32 {return f();} fn f() -> i32 {return 42;}";
    r.overlays[r.root] = data;
    auto a = huc0_analyze(r);
    test::valid(a);
    auto id = a.sources().find(r.root).value();
    auto where = data.find("f();");
    auto f = a.symbol_at(id, where);
    CHECK(f && f->name == "f");
    CHECK(f->declaration.begin == data.find("f()"));
    CHECK(f->definition.begin == data.rfind("f()"));
    CHECK(a.references(id, where).size() == 3);
    CHECK(a.type_at(id, data.find("42")).value() == "i32");
    r.overlays[r.root] =
        "module app; fn good() -> i32 {return 7;} fn broken() -> i32 {return missing;}";
    auto b = huc0_analyze(r);
    CHECK(!b.succeeded());
    CHECK(b.symbol_at(id, r.overlays[r.root].find("good"))->name == "good");
    CHECK(a.symbol_at(id, where)->definition == f->definition);
}
TEST(analysis_cancellation) {
    std::stop_source source;
    AnalysisRequest request{.root = "cancel.huc0", .overlays = {{"cancel.huc0", "module x;"}}};
    request.cancellation = source.get_token();
    source.request_stop();
    auto snapshot = huc0_analyze(request);
    CHECK(snapshot.cancelled() && !snapshot.succeeded());
    CHECK(!snapshot.type_at(FileId{0}, 0));
    CHECK(!snapshot.symbol_at(FileId{0}, 0));
    CHECK(snapshot.declarations(FileId{0}).empty());
    CHECK(!snapshot.layout_at(FileId{0}, 0));
    CHECK(!snapshot.control_flow_at(FileId{0}, 0));
}
TEST(compiler_reproducibility) {
    test::Program p(OptimizationLevel::O2);
    p.source("module demo.test; fn main() -> i32 {return 42;}");
    auto first = p.compile();
    std::vector<std::string> expected;
    for (auto &file : first.artifacts)
        expected.push_back(test::read(file.path));
    auto again = p.compile();
    for (size_t i = 0; i < again.artifacts.size(); ++i)
        CHECK(expected.at(i) == test::read(again.artifacts[i].path));
    CHECK(first.analysis.mir_dump() == again.analysis.mir_dump());
}

TEST(analysis_inherited_method) {
    AnalysisRequest request{.root = "app.huc0"};
    auto &src = request.overlays[request.root];
    src = R"(module app;
struct [virtual] Base { fn [virtual] key(&self) -> i32 { return 7; } }
struct Leaf : Base {}
let slot: fn [virtual] (Leaf*) -> i32 = Leaf::key;
let impl_addr: fn(Leaf*) -> i32 = Leaf::key;
)";
    auto snapshot = huc0_analyze(request);
    test::valid(snapshot);
    auto id = snapshot.sources().find(request.root).value();
    auto first = src.find("key;");
    auto second = src.rfind("key;");
    CHECK(snapshot.symbol_at(id, first)->definition.begin == src.find("key("));
    CHECK(snapshot.type_at(id, first).value() == "fn [virtual](Leaf*) -> i32");
    CHECK(snapshot.type_at(id, second).value() == "fn(Leaf*) -> i32");
    CHECK(snapshot.references(id, first).size() == 3);
}

TEST(analysis_revision_index) {
    AnalysisRequest req{.root = "app.huc0", .revision = 51};
    auto &root = req.overlays[req.root];
    root = "module app; pub import lib.core as api; fn get(n:i32)->i32{return api::read(n);}";
    auto &lib = req.overlays["lib/core.huc0"];
    lib = R"(module lib.core;
extern "C" {
#include "config.h"
}
pub fn read(x:i32)->i32 { return c::coefficient*x; })";
    req.overlays["lib/config.h"] = "enum {coefficient = 2};";
    auto first = huc0_analyze(req);
    test::valid(first);
    auto file = first.sources().find(req.root).value();
    CHECK(first.revision() == 51);
    auto &graph = first.dependencies();
    CHECK(graph.modules.size() == 2 && graph.modules.front().name == "lib.core");
    auto &edge = graph.modules.back().imports.at(0);
    CHECK(edge.alias == "api" && edge.reexport && edge.module == "lib.core");
    CHECK(first.sources().text(edge.site) == "pub import lib.core as api;");
    CHECK(first.type_at(file, root.find("i32")).value() == "i32");
    auto read = first.symbol_at(file, root.find("read")).value();
    CHECK(first.sources().text(read.definition) == "read");
    CHECK(first.references(file, root.find("read")).size() == 2);
    CHECK(!first.type_at(file, root.size()));
    CHECK(!first.symbol_at(FileId{99}, 0));
    CHECK(graph.c_files.size() == 1 && graph.c_files[0].module == "lib.core");
    req.overlays["lib/config.h"] = "enum {coefficient = 3};";
    ++req.revision;
    auto next = huc0_analyze(req);
    test::valid(next);
    CHECK(next.revision() == 52 && first.revision() == 51);
    CHECK(graph.c_files[0].digest != next.dependencies().c_files.at(0).digest);
    CHECK(graph.modules[0].digest == next.dependencies().modules[0].digest);
}

TEST(analysis_new_names) {
    AnalysisRequest r{.root = "app.huc0"};
    auto &src = r.overlays[r.root];
    src = R"(module app;
import core as api;
struct Frame {let cell:api::Cell;}
let off:usize=offset_of<Frame>(.cell.value);
fn run(tag:api::Kind)->i32{
    let done:i32=3;
    goto done;
    label done: switch(tag){
        case api::Kind::on { return done; }
        case api::Kind::off { return 0; }
    }
}
fn call()->i32{return api::panic();}
)";
    auto &lib = r.overlays["core.huc0"];
    lib = R"(module core;
pub enum Kind:u8{off,on}
pub union Cell{let mut value:i32;}
pub fn panic()->i32{return 7;}
)";
    auto snapshot = huc0_analyze(r);
    test::valid(snapshot);
    auto file = snapshot.sources().find(r.root).value();
    auto other = snapshot.sources().find("core.huc0").value();
    auto label = snapshot.symbol_at(file, src.find("done;")).value();
    CHECK(label.declaration.begin == src.find("done: switch"));
    CHECK(snapshot.references(file, label.declaration.begin).size() == 2);
    CHECK(snapshot.symbol_at(file, src.rfind("done;"))->declaration.begin == src.find("done:i32"));
    auto member = snapshot.symbol_at(file, src.find("value")).value();
    CHECK(member.definition.file == other && member.definition.begin == lib.find("value"));
    auto tag = snapshot.symbol_at(file, src.find("on {")).value();
    CHECK(tag.definition.file == other && tag.definition.begin == lib.find("on}"));
    CHECK(snapshot.type_at(file, src.find("on {")).value() == "Kind");
    CHECK(snapshot.type_at(file, src.find("offset_of")).value() == "usize");
    CHECK(snapshot.symbol_at(file, src.find("panic"))->definition.file == other);
    CHECK(snapshot.syntax_dump().find("switch") != std::string::npos);
    CHECK(snapshot.mir_dump().find("switch") != std::string::npos);
}

TEST(analysis_type_completion) {
    AnalysisRequest r{.root = "app.huc0"};
    auto &src = r.overlays[r.root];
    src = R"(module app;
struct Node;
type Alias = Node;
fn accept(pending:Node)->void;
struct Node {
    fn width()->usize { return size_of<Alias>(); }
    fn get(&self)->i32 { return self.value; }
    fn initial()->i32 { return 7; }
    let value:i32 = Node::initial();
}
fn accept(actual:Node)->void {}
impl Node { fn make()->i32; }
fn use()->i32 {return Node::make();}
impl Node { fn make()->i32 {return 42;} }
)";
    auto snapshot = huc0_analyze(r);
    test::valid(snapshot);
    auto file = snapshot.sources().find(r.root).value();
    CHECK(!snapshot.layout_at(file, src.find("Node")));
    CHECK(!snapshot.layout_at(file, src.find("Alias")));
    CHECK(!snapshot.layout_at(file, src.find("pending")));
    CHECK(!snapshot.layout_at(file, src.find("Node::initial")));
    CHECK(snapshot.layout_at(file, src.find("self.value"))->size == 4);
    CHECK(snapshot.layout_at(file, src.find("actual"))->size == 4);
    CHECK(snapshot.layout_at(file, src.rfind("Alias"))->size == 4);
    auto field = snapshot.symbol_at(file, src.find("value")).value();
    CHECK(field.definition.begin == src.rfind("value"));
    auto make = snapshot.symbol_at(file, src.find("make();")).value();
    CHECK(make.declaration.begin == src.find("make"));
    CHECK(make.definition.begin == src.rfind("make"));
    CHECK(snapshot.references(file, make.occurrence.begin).size() == 3);
}

TEST(analysis_first_error) {
    // Tools can still query everything that was checked before the error.
    AnalysisRequest r{.root = "app.huc0"};
    auto &src = r.overlays[r.root];
    src = R"(module app;
struct First {let x:i32;}
struct Item {
    let mut count:i32;
    let mut name:Missing;
    fn get(&self)->Other { return self.count; }
}
fn late(item:Item*)->i32 { return unknown; }
)";
    auto snapshot = huc0_analyze(r);
    CHECK(snapshot.diagnostics().size() == 1);
    CHECK(snapshot.diagnostics().front().span.begin == src.find("Missing"));
    auto file = snapshot.sources().find(r.root).value();
    CHECK(snapshot.layout_at(file, src.find("First")).value().size == 4);
    CHECK(snapshot.symbol_at(file, src.find("count")).value().type == "i32");
    CHECK(!snapshot.layout_at(file, src.find("Item")));
    CHECK(!snapshot.symbol_at(file, src.find("late")));
    CHECK(snapshot.mir_dump().empty());
    src = R"(module app;
struct [nocopy] Handle {fn [fieldwise] init(&mut self);}
fn close(h:Handle)->void {}
fn early()->i32 { return 1; }
fn twice()->void { let mut h:Handle=Handle(); close(h); close(h); }
fn late()->i32 { return 2; }
)";
    auto flow = huc0_analyze(r);
    CHECK(flow.diagnostics().size() == 1);
    CHECK(flow.diagnostics().front().id == D::err_inactive_root);
    CHECK(flow.control_flow_at(file, src.find("return 1")));
    CHECK(!flow.control_flow_at(file, src.find("return 2")));
}

TEST(analysis_stops_inside_declaration) {
    // These names stand after the error, so nothing may look them up. No
    // expression or type with an error inside gets a type.
    AnalysisRequest r{.root = "app.huc0"};
    auto &src = r.overlays[r.root];
    for (auto text :
         {"fn f()->void {for(let i:i32=missing;later<1;later+1){}}",
          "fn f()->void {for(;missing;later+1){later;}}",
          "fn f()->i32 {return pair(missing,later);}",
          "fn f()->i32 {return Pair(missing,later).tail;}",
          "fn f()->i32 {return missing ? later : later;}",
          "fn f()->i32 {return true ? missing : later;}",
          "fn f()->i32 {return missing+later;}",
          "fn f()->bool {return false && (old later>0);}",
          "fn f()->void {[missing,later];}",
          "fn f(p:mut i32*)->void {p[missing]=later;}",
          "fn f(n:i32)->void {switch(n){case missing,later {later;} else {}}}",
          "struct S {let x:i32; let y:i32; fn init(&mut self):x=missing,y=later {later;}}",
          "struct S {let x:i32=missing; let y:Later;}",
          "struct S {let x:Missing; let y:Later;}",
          "struct S:Missing {let y:Later;}",
          "struct [typo] S:Later {let y:Later;}",
          "struct S; pub struct S {let y:Later;}",
          "fn g()->i32; pub fn g()->i32 {return later;}",
          "fn f(x:Missing*,y:Later)->i32;",
          "fn [typo] f(x:Later)->i32 {return later;}",
          "type F=fn(Missing,Later)->i32;",
          "let x:Missing=later;",
          "let [typo] x:i32=later;",
          "impl Missing {fn f(x:Later)->i32 {return later;}}"}) {
        src = std::string("module app; let later:i32=1; struct [base] Later {} "
                          "fn pair(a:i32,b:i32)->i32 {return a;} struct Pair {let head:i32; "
                          "let tail:i32; fn [fieldwise] init(&mut self,head:i32,tail:i32);} ") +
              text;
        auto a = huc0_analyze(r);
        CHECK(a.diagnostics().size() == 1);
        auto file = a.sources().find(r.root).value();
        bool stopped = !a.type_at(file, a.diagnostics().front().span.begin);
        for (auto name : {"later", "Later", "tail"})
            stopped &= a.references(file, src.find(name)).size() == 1;
        if (!stopped)
            throw std::runtime_error(std::string("checked after the error: ") + text);
    }
}

TEST(analysis_error_type) {
    // The checker marks a wrong expression with an internal type. Tools see
    // the declared type of the name instead. The three C types have no HUC
    // form, so these names show no type.
    AnalysisRequest r{.root = "app.huc0"};
    auto &src = r.overlays[r.root];
    for (auto [text, name, type] :
         {std::array{"fn f(s:Shape*)->void {s->grow();}", "grow", "fn(mut Shape*) -> void"},
          {"fn f(s:Shape*)->void {s->area;}", "area", "fn(Shape*) -> i32"},
          {"fn f(s:Shape*)->i32 {return s->Shape::area();}", "area", "fn(Shape*) -> i32"},
          {"let g:fn(Shape*)->i32=Shape::area;", "area", "fn(Shape*) -> i32"},
          {"fn f(b:Box*)->void {b->open;}", "open", "fn(Box) -> void"},
          {"fn f()->void {c::wide();}", "wide", ""},
          {"fn f()->void {c::huge;}", "huge", ""},
          {"fn f(p:c::struct_Pair*)->void {p->high;}", "high", ""}}) {
        src = std::string("module app; struct [virtual] Shape {fn [abstract] area(&self)->i32; "
                          "fn grow(&mut self)->void {}} struct Box {fn open(self)->void {}} "
                          "extern \"C\" {__int128 wide(void); extern __int128 huge; "
                          "struct Pair {__int128 high; int low;};} ") +
              text;
        auto a = huc0_analyze(r);
        CHECK(a.diagnostics().size() == 1);
        auto file = a.sources().find(r.root).value();
        auto use = static_cast<uint32_t>(src.rfind(name));
        CHECK(a.symbol_at(file, use).value().type == type);
        CHECK(a.type_at(file, use).value_or("") == type);
        for (uint32_t i = 0; i < src.size(); ++i)
            CHECK(a.type_at(file, i).value_or("").find("<error>") == std::string::npos);
    }
}

TEST(analysis_c_name_error) {
    AnalysisRequest r{.root = "app.huc0"};
    auto &src = r.overlays[r.root];
    const std::string head = "module app; extern \"C\" {enum Wide : unsigned __int128 {TOP=7}; "
                             "struct Tag {int a;}; int struct_Tag(void);} let value:i32=";
    // HUC has no type for this constant, so the sum has no type and no value.
    src = head + "1+c::TOP;";
    auto wide = huc0_analyze(r);
    CHECK(wide.diagnostics().size() == 1 && wide.diagnostics().front().id == D::err_c_type);
    auto file = wide.sources().find(r.root).value();
    CHECK(!wide.type_at(file, src.find("1+c")));
    // This name means a structure and a function. Tools link it to neither.
    src = head + "c::struct_Tag();";
    auto tag = huc0_analyze(r);
    CHECK(tag.diagnostics().size() == 1 && tag.diagnostics().front().id == D::err_c_tag);
    CHECK(!tag.symbol_at(file, src.rfind("struct_Tag")));
}

TEST(analysis_rejected_definition) {
    AnalysisRequest r{.root = "app.huc0"};
    auto &src = r.overlays[r.root];
    for (auto text : {"fn item(a:i32)->i32; fn item(b:i64)->i32 {return 0;}",
                      "fn item(a:i32)->i32; pub fn item(b:i32)->i32 {return 0;}",
                      "struct item; pub struct item {}", "struct item; struct [typo] item {}",
                      "union item; union [typo] item {let mut x:i32;}"}) {
        src = std::string("module app; ") + text;
        auto a = huc0_analyze(r);
        CHECK(a.diagnostics().size() == 1);
        auto id = a.diagnostics().front().id;
        CHECK(id == D::err_forward_mismatch || id == D::err_unknown_attribute);
        auto file = a.sources().find(r.root).value();
        auto forward = a.symbol_at(file, src.find("item")).value();
        CHECK(forward.definition == forward.declaration);
        CHECK(!a.symbol_at(file, src.rfind("item")));
    }
}

TEST(analysis_first_c_error) {
    // Both sections have a C unit. The error is in the first one.
    AnalysisRequest r{.root = "app.huc0"};
    r.overlays = {{r.root, "module app;\nextern \"C\" {\n#include \"one.h\"\n}\n"
                           "module app.part;\nextern \"C\" {\n#include \"two.h\"\n}\n"},
                  {"one.h", "int bad(Missing);\n"},
                  {"two.h", "int good(void);\n"}};
    auto a = huc0_analyze(r);
    CHECK(a.diagnostics().size() == 1);
    CHECK(a.is_input("one.h") && !a.is_input("two.h"));
    r.overlays["one.h"] = "int fine(void);\n";
    test::valid(huc0_analyze(r));
}

TEST(analysis_failed_layout) {
    AnalysisRequest r{.root = "app.huc0"};
    auto &src = r.overlays[r.root];
    for (auto decl :
         {"struct Item:Missing {let x:i32;}", "struct Item {let bad:Missing*; let x:i32;}",
          "struct Item {let [align(1)] x:i32;}", "struct [align(1)] Item {let x:i32;}",
          "struct [pack(3)] Item {let x:i32;}", "struct Item {let x:i32; let x:i64;}",
          "enum Item:u8 {a, b=Item::c}"}) {
        src = std::string("module app; ") + decl;
        auto a = huc0_analyze(r);
        CHECK(a.diagnostics().size() == 1);
        CHECK(!a.layout_at(a.sources().find(r.root).value(), src.find("Item")));
    }
    src = "module app; struct [base] Base{let tag:i64;} struct Item:Base{let x:i32;"
          "fn read(&self)->i32{return missing;}}";
    auto a = huc0_analyze(r);
    CHECK(a.diagnostics().size() == 1);
    auto file = a.sources().find(r.root).value();
    auto layout = a.layout_at(file, src.find("Item")).value();
    CHECK(layout.size == 16 && layout.fields.at(1).bit_offset == 64);
}

TEST(analysis_shared_snapshot) {
    test::Program p(OptimizationLevel::O0);
    p.request.root = HUC_TEST_ROOT "/tests/debug/choices.huc0";
    auto result = p.compile();
    const auto file = result.analysis.sources().find(p.request.root).value();
    auto &source = *result.analysis.sources()[file].buffer;
    auto here = static_cast<uint32_t>(source.find("return v;"));
    auto tag = static_cast<uint32_t>(source.find("Kind"));
    auto use = static_cast<uint32_t>(source.find("->integer")) + 2;
    std::atomic<unsigned> successes{0};
    {
        std::vector<std::jthread> readers;
        for (unsigned i = 0; i < 8; ++i) {
            readers.emplace_back([&, snapshot = result.analysis, map = result.instructions] {
                for (int n = 0; n < 20; ++n) {
                    auto matches = map.for_source({file, here, here + 9});
                    auto symbol = snapshot.symbol_at(file, use);
                    auto layout = snapshot.layout_at(file, tag);
                    auto flow = snapshot.control_flow_at(file, here);
                    if (matches.empty() || map.at(matches[0].begin) != matches[0] || !symbol ||
                        symbol->name != "integer" || !layout || layout->size != 1 || !flow ||
                        flow->function.name != "inspect")
                        return;
                }
                ++successes;
            });
        }
    }
    CHECK(successes == 8);
}

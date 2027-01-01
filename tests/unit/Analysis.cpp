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
TEST(analysis_lifetime_field_references) {
    AnalysisRequest r{.root = "fields.huc0"};
    auto &source = r.overlays[r.root];
    source = R"(module fields;
struct Item { fn [fieldwise] init(&mut self); fn drop(&mut self)->void{} }
struct Box { let mut item: Item; }
fn f(mut box: Box)->void {
    drop box.item;
    box.item.[active] = false;
    box.item = Item();
}
)";
    auto snapshot = huc0_analyze(r);
    test::valid(snapshot);
    auto file = snapshot.sources().find(r.root).value();
    auto declaration = source.find("item:");
    CHECK(snapshot.references(file, declaration).size() == 4);
    for (auto pos = source.find("box.item"); pos != source.npos;
         pos = source.find("box.item", pos + 1)) {
        auto member = snapshot.symbol_at(file, pos + 4);
        CHECK(member && member->declaration.begin == declaration);
    }
    source.replace(source.find("box.item = Item();"), 18, "drop box.item;");
    auto broken = huc0_analyze(r);
    CHECK(!broken.succeeded());
    CHECK(broken.diagnostics().size() == 1);
    CHECK(broken.diagnostics().front().id == D::err_inactive_root);
    CHECK(snapshot.references(file, declaration).size() == 4);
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
    CHECK(snapshot.type_at(file, src.find("offset_of")).value() == "u64");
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
    CHECK(snapshot.layout_at(file, src.find("Node::initial"))->size == 4);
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
          "struct S {let x:i32=missing; let y:i32=later; fn get()->i32 {return later;}}",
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

TEST(analysis_constant_conditions) {
    const std::string types = R"(module app;
struct T {
    let mut n: i32;
    fn [fieldwise] init(&mut self, n: i32);
    fn drop(&mut self) -> void {}
}
struct Box { let mut item: T; fn init(&mut self) : item = T(1) {} }
struct Link { let mut next: mut Link*; fn init(&mut self) {} fn drop(&mut self) -> void {} }
struct Guard { let t: T*; fn [fieldwise] init(&mut self, t: T*); fn drop(&mut self) -> void {} }
union U { let mut item: T; let mut code: i32; }
let mut table: i32[4];
fn one() -> i32 { return 1; }
fn sum(a: i32, b: i32) -> i32 { return a + b; }
fn grow(mut t: T) -> T { return t; }
fn renew(t: T*) -> T { return T(t->n); }
fn stop() -> never { stop(); }
fn main() -> i32 { return 0; }
)";
    auto check = [&](std::string code, std::string condition, std::string_view warning,
                     size_t count) {
        for (size_t i; (i = code.find('$')) != code.npos;)
            code.replace(i, 1, "(" + condition + ")");
        AnalysisRequest r{.root = "app.huc0"};
        r.overlays[r.root] = types + code;
        r.warnings.optional = true;
        auto a = huc0_analyze(r);
        auto &all = a.diagnostics();
        bool error = count && warning.starts_with("err-");
        if (a.succeeded() == error || all.size() != count ||
            (count && diag::lookup(all.front().id).code != warning))
            throw std::runtime_error(code + "\nexpected " + std::to_string(count) + " " +
                                     std::string(warning) + "\n" + test::messages(a));
    };
    const std::array<const char *, 4> skips{"false", "1 == 2", "size_of<i32>() == 8",
                                            "false && table[0] == 1"};
    using Case = std::pair<const char *, const char *>;
    for (auto [warning, code] : {
             Case{"err-empty-slot", "fn f(p: mut T*) -> void { *p = T($ ? p->n : 1); }"},
             Case{"err-empty-slot", "fn f(mut t: T) -> void { init_at(&t, T($ ? t.n : 1)); }"},
             Case{"err-empty-slot",
                  "fn f(p: mut Link*) -> void { if ($) { *p = take *p->next; } }"},
             Case{"warn-self-address",
                  "struct N { let me: N* = $ ? &self : null; fn init(&mut self) {} }"},
             Case{"warn-result-alias",
                  "fn f(b: mut Box*) -> void { b->item = renew($ ? &b->item : null); }"},
             Case{"err-empty-slot", "fn f(p: mut T*) -> void { if ($) { *p = grow(old *p); } }"},
             Case{"warn-global-order", "fn g() -> i32; let a: i32 = g(); let b: i32 = one();"
                                       "fn g() -> i32 { return $ ? b : 1; }"},
             Case{"err-empty-slot", "fn f(mut u: U, v: U*) -> void {"
                                    "while ($) { u = *v; drop_at(&u.item); break; } }"},
             Case{"warn-byte-slot",
                  "fn f(b: u8[4]) -> i64 { return $ ? *ptr_as<i64*>(&b[0]) : 1; }"},
             Case{"warn-return-local-address", "fn f(n: i32) -> i32* { return $ ? &n : null; }"},
             Case{"warn-array-bounds", "fn f() -> void { for (; $; table[4] = 1) {} }"},
             Case{"warn-conditional-move", "fn f(mut a: T) -> i32 { return ($ ? a : T(1)).n; }"},
             Case{"warn-null-dereference",
                  "fn f() -> void { let p: T* = null; if ($) { let n: i32 = p->n; } }"},
             Case{"warn-constant-comparison", "fn f(b: u8) -> bool { return $ && b < 300; }"},
         }) {
        check(code, "table[0] == 1", warning, 1);
        check(code, "1 == 1", warning, 1);
        for (auto condition : skips)
            check(code, condition, warning, 0);
    }
    // The call runs at startup, but no value it returns can reach the other arm.
    for (auto code : {"let a: bool = $ || one() < (1 << 40);", "let a: i32 = $ ? 1 : table[4];",
                      "let a: bool = !$ && table[4] == 0;"})
        check(code, "as<u8>(one()) < 256", "warn-constant-comparison", 1);
    // A global that evaluates a field default changes none of its warnings.
    for (auto global : {"", "let g: N = N();"}) {
        auto code = std::string("struct N { let me: N* = $ ? &self : null;"
                                "let far: i32* = $ ? &table[9] : null;"
                                "fn [fieldwise] init(&mut self); }") +
                    global;
        check(code, "table[0] == 1", "warn-self-address", 2);
        for (auto condition : skips)
            check(code, condition, "", 0);
    }
    // The code after such a condition still runs.
    for (auto condition : {"1 == 2 && table[0] == 1", "1 == 1 || table[0] == 1"})
        check("fn f(mut t: T) -> void { if $ {} drop_at(&t); }", condition, "err-empty-slot", 1);
    // It sees the facts of each side that gets there. Nothing runs after an
    // `if` that always leaves. Count the diagnostics for a runtime, a true and a
    // false value.
    struct Flow {
        const char *warning, *code;
        size_t runtime, yes, no;
    };
    for (auto &[warning, code, runtime, yes, no] : {
             Flow{"err-empty-slot",
                  "fn f(p: mut T*) -> T { if ($) { drop_at(p); } else { drop_at(p); }"
                  "return T(p->n); }",
                  1, 1, 1},
             Flow{"err-empty-slot",
                  "fn f(p: mut T*) -> T { if ($) { drop_at(p); } return T(p->n); }", 0, 1, 0},
             Flow{"err-empty-slot",
                  "fn f(p: mut T*) -> T { drop_at(p); if ($) { init_at(p, T(2)); }"
                  "return T(p->n); }",
                  0, 0, 1},
             Flow{"err-empty-slot",
                  "fn f(mut t: T) -> T { let q: T* = &t; let n: i32 = $ ? grow(t).n : grow(t).n;"
                  "return T(q->n); }",
                  1, 1, 1},
             Flow{"err-empty-slot",
                  "fn f(mut t: T) -> T { let q: T* = &t; let b: bool = $ && grow(t).n == 1;"
                  "return T(q->n); }",
                  0, 1, 0},
             Flow{"err-empty-slot",
                  "fn f(mut t: T) -> T { let q: T* = &t; let b: bool = $ || grow(t).n == 1;"
                  "return T(q->n); }",
                  0, 0, 1},
             Flow{"err-empty-slot",
                  "fn f(p: mut T*) -> T { if ($) { drop_at(p); return T(1); } return T(p->n); }", 0,
                  0, 0},
             Flow{"err-empty-slot",
                  "fn f(p: mut T*) -> T { if ($) { return T(1); } else { drop_at(p); }"
                  "return T(p->n); }",
                  1, 0, 1},
             Flow{"err-empty-slot",
                  "fn f(p: mut T*) -> T { drop_at(p); while ($) { init_at(p, T(2)); break; }"
                  "return T(p->n); }",
                  0, 0, 1},
             Flow{"warn-array-bounds", "fn f() -> i32 { if ($) { return 0; } return table[4]; }", 1,
                  0, 1},
             Flow{"warn-array-bounds", "fn f() -> i32 { while ($) {} return table[4]; }", 1, 0, 1},
             Flow{"warn-array-bounds",
                  "fn f() -> i32 { if ($) { return 1; }"
                  "label rows: while (table[4] == 0) { break rows; } return 0; }",
                  1, 0, 1},
             Flow{"warn-array-bounds",
                  "fn f() -> void { for (;; table[4] = 1) { if ($) { continue; } break; } }", 1, 1,
                  0},
             Flow{"warn-array-bounds",
                  "fn f() -> i32 { if ($) { goto far; } return 0; label far: return table[4]; }", 1,
                  1, 0},
             Flow{"warn-array-bounds",
                  "fn f(n: i32) -> i32 { goto end; label far: if (n == 1) { return table[4]; }"
                  "label end: if ($) { goto far; } return 0; }",
                  1, 1, 0},
             Flow{"warn-array-bounds",
                  "fn f() -> i32 { switch ($) { case true { return 1; } case false {} }"
                  "return table[4]; }",
                  1, 0, 1},
             Flow{"warn-array-bounds", "fn f() -> i32 { $ && stop(); return table[4]; }", 1, 0, 1},
             Flow{"warn-array-bounds", "fn f() -> void { for (;; $ && stop(), table[4] = 1) {} }",
                  1, 0, 1},
             Flow{"warn-array-bounds", "fn f() -> void { for (;; table[4] = 1, $ && stop()) {} }",
                  1, 1, 1},
             Flow{"warn-array-bounds", "fn f() -> i32 { return sum($ ? stop() : 1, table[4]); }", 1,
                  0, 1},
             Flow{"warn-array-bounds",
                  "fn f() -> i32 { return sum($ ? stop() : 1, (old table[4])); }", 1, 1, 1},
             Flow{"warn-array-bounds",
                  "fn f() -> i32 { return sum(table[4], (old ($ ? stop() : 1))); }", 1, 0, 1},
             Flow{"warn-array-bounds",
                  "fn f() -> i32 { return sum((old ($ ? stop() : 1)), (old table[4])); }", 1, 0, 1},
             Flow{"warn-array-bounds",
                  "fn f() -> void { for (let i: i32 = $ ? stop() : 1; table[4] == i;) {} }", 1, 0,
                  1},
             Flow{"warn-array-bounds", "fn f() -> i32 { return stop() + table[4]; }", 0, 0, 0},
             Flow{"err-empty-slot",
                  "fn f(p: mut T*) -> void { *p = T(sum(p->n, $ ? stop() : 0)); }", 1, 1, 1},
             Flow{"err-empty-slot",
                  "fn f(p: mut T*) -> void { init_at(p, T(sum($ ? stop() : 0, p->n))); }", 1, 0, 1},
             Flow{"err-empty-slot",
                  "fn f(p: mut T*, b: bool) -> T { drop_at(p); for (;; $ && stop()) {"
                  "if (b) { break; } init_at(p, T(1)); } return T(p->n); }",
                  0, 1, 0},
             Flow{"err-empty-slot",
                  "fn f(mut t: T) -> T { let q: T* = &t; let n: i32 = $ ? grow(t).n : stop();"
                  "return T(q->n); }",
                  1, 1, 0},
             Flow{"warn-return-local-address",
                  "fn f(x: i32) -> i32* { return ($ ? stop() : true) ? &x : null; }", 1, 0, 1},
             Flow{"err-empty-slot",
                  "fn f(p: mut T*) -> T { switch ($) { case true { drop_at(p); } case false {} }"
                  "return T(p->n); }",
                  0, 1, 0},
             Flow{"err-empty-slot",
                  "fn f(mut t: T) -> void { switch ($) { case true { drop_at(&t); } case false {} }"
                  "}",
                  0, 1, 0},
             Flow{"err-empty-slot", "fn f(mut t: T) -> void { if ($) { drop_at(&t); } }", 0, 1, 0},
             Flow{"err-empty-slot",
                  "fn f(mut t: T) -> void { drop_at(&t); if (!$) { init_at(&t, T(2)); } }", 0, 1,
                  0},
             Flow{"warn-array-bounds",
                  "fn f() -> void { for (;; table[4] = 1) { if ($) { break; } else { return; } } }",
                  0, 0, 0},
             Flow{"err-empty-slot",
                  "fn f(p: mut T*) -> T { while (true) { if ($) { drop_at(p); break; } }"
                  "return T(p->n); }",
                  1, 1, 0},
             Flow{"warn-array-bounds",
                  "fn f(n: i32) -> i32 { while (n == 1) { switch (n) { case 1 { if ($) { break; } }"
                  "else { return 1; } } table[4] = 1; } return 0; }",
                  1, 0, 1},
             Flow{"warn-global-order",
                  "fn g() -> i32; let a: i32 = g(); let b: i32 = one();"
                  "fn g() -> i32 { if ($) { return 1; } return b; }",
                  1, 0, 1},
             Flow{"warn-array-bounds",
                  "fn f(n: i32) -> void { if (n == 1 && $) { let n0: i32 = table[4]; } }", 1, 1, 0},
             Flow{"warn-array-bounds",
                  "fn f(n: i32) -> i32 { if (n == 1 || $) { return 0; } return table[4]; }", 1, 0,
                  1},
             Flow{
                 "warn-array-bounds",
                 "fn f(n: i32) -> void { if (!(n == 1 && $)) { return; } let n0: i32 = table[4]; }",
                 1, 1, 0},
             Flow{"warn-array-bounds", "fn f() -> void { table[4] = $ ? stop() : 1; }", 1, 0, 1},
             Flow{"warn-array-bounds", "fn f() -> void { table[4] += $ ? stop() : 1; }", 1, 1, 1},
             Flow{"warn-byte-slot",
                  "fn f(mut b: u8[4]) -> void { *ptr_as<mut i64*>(&b[0]) = $ ? stop() : 1; }", 1, 0,
                  1},
             Flow{"err-empty-slot",
                  "fn f(mut t: T) -> void { let p: mut T* = &t; drop_at(p);"
                  "if ($) { return; } init_at(p, T(1)); }",
                  1, 1, 0},
         }) {
        check(code, "table[0] == 1", warning, runtime);
        check(code, "1 == 1", warning, yes);
        for (auto condition : skips)
            check(code, condition, warning, no);
    }
    // Only the linker knows whether a weak C symbol exists.
    check("extern \"C\" { __attribute__((weak)) int hook(void); }"
          "fn f() -> void { if (c::hook) { let n0: i32 = table[4]; } else { let n1: i32 = "
          "table[5]; } }",
          "", "warn-array-bounds", 2);
    // The address is non-null, but its numeric switch value needs the linker.
    check("fn f() -> void { switch (ptr_as<usize>(&table[0])) {"
          "case 1 { let n0: i32 = table[4]; } else { let n1: i32 = table[5]; } } }",
          "", "warn-array-bounds", 2);
}

TEST(analysis_discarded_result_hints) {
    AnalysisRequest r{.root = "discard.huc0"};
    r.overlays[r.root] = R"(module discard;
fn stop()->void{}
fn process(n:i32)->void{}
fn value()->i32{return 1;}
fn probe(mut a:i32, fixed:i32)->void {
    a == value();
    fixed == 5;
    stop;
    process;
    if(false){a + 2;}
}
)";
    auto result = huc0_analyze(r);
    test::valid(result);
    auto &messages = result.diagnostics();
    CHECK(messages.size() == 4);
    for (auto &m : messages)
        CHECK(m.id == D::warn_discarded_value);
    CHECK(result.sources().text(messages[0].span) == "==");
    CHECK(messages[0].detail == "did you mean '='?");
    CHECK(messages[1].detail.empty());
    CHECK(result.sources().text(messages[2].span) == "stop");
    CHECK(messages[2].detail == "call it with '()'");
    CHECK(messages[3].detail.empty());
}

TEST(analysis_ended_storage_has_priority) {
    AnalysisRequest r{.root = "test.huc0"};
    r.overlays[r.root] = R"(module test;
fn probe()->void{
    let mut p:i32* = null;
    { let x:i32=5; p=&x; }
    *p;
}
)";
    for (auto enabled : {true, false}) {
        r.warnings.overrides["warn-discarded-value"] = enabled;
        r.warnings.as_errors = true;
        auto s = huc0_analyze(r);
        CHECK(!s.succeeded() && s.diagnostics().size() == 1);
        auto &d = s.diagnostics().front();
        CHECK(d.id == D::err_empty_slot && !d.promoted);
        CHECK(s.sources().text(d.span) == "*p");
        CHECK(d.message().find("storage for 'x' has ended") != std::string::npos);
        CHECK(d.notes.size() == 1 && d.notes[0].id == D::note_ended);
        CHECK(s.sources().text(d.notes[0].span) == "}");
    }
}

TEST(analysis_null_operation_warnings) {
    AnalysisRequest r{.root = "app.huc0"};
    r.overlays[r.root] = R"(module app;
struct Item { fn read(&self) -> i32 { return 1; } }
fn f(n:i32) -> void {
    let first: i32 = *as<i32*>(null);
    let indexed: i32 = as<i32*>(null)[n];
    volatile_load(ptr_as<i32*>(0usize));
    ptr_as<Item*>(0usize)->read();
}
)";
    r.warnings.optional = true;
    for (bool enabled : {true, false}) {
        r.warnings.overrides["warn-undefined-operation"] = enabled;
        auto result = huc0_analyze(r);
        test::valid(result);
        CHECK(result.diagnostics().size() == 4);
        for (auto &msg : result.diagnostics())
            CHECK(msg.id == (enabled ? D::warn_undefined_operation : D::warn_null_dereference));
    }
    r.warnings.optional = false;
    CHECK(huc0_analyze(r).diagnostics().empty());
}

TEST(analysis_imported_address) {
    AnalysisRequest r{.root = "app.huc0"};
    r.overlays["storage.huc0"] = R"(module storage;
pub let mut bytes: u8[8];
pub let address: usize = ptr_as<usize>(&bytes[0]);
)";
    r.overlays["view.huc0"] =
        "module view; import storage; pub let start: usize = storage::address;";
    r.overlays[r.root] = R"(module app;
import view;
import storage;
fn read() -> u8 {
    let n: usize = view::start;
    let last: u8 = *ptr_as<u8*>(n + 7usize);
    let past: u8 = *ptr_as<u8*>(storage::address + 8usize);
    return *ptr_as<u8*>((n | view::start) + 9usize);
}
fn main() -> i32 { return 0; }
)";
    auto a = huc0_analyze(r);
    CHECK(a.succeeded());
    CHECK(a.diagnostics().size() == 2);
    for (const auto &diag : a.diagnostics()) {
        CHECK(diag.id == D::warn_byte_slot);
        CHECK(!diag.notes.empty());
        CHECK(diag.notes.front().span.file == a.sources().find("storage.huc0").value());
        CHECK(a.sources().text(diag.notes.front().span) == "bytes");
    }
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

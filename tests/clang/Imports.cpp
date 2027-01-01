#include "support/Fixture.h"
#include "support/Programs.h"

namespace {
using namespace huc;
using test::Fixture;

TEST(c_through_huc_only_modules) {
    test::Program app(OptimizationLevel::O0);
    auto &r = app.request;
    r.overlays[app.tmp.path / "native.huc0"] = R"(module native;
extern "C" {
#define BASE 40
int load(void){ return BASE; }
})";
    r.overlays[app.tmp.path / "middle.huc0"] = "module middle; pub import native;";
    r.overlays[app.tmp.path / "wrapper.huc0"] = "module wrapper; pub import middle;";
    app.source(R"(module app;import wrapper;
extern "C" {int answer(void){return load()+2;}}
fn main()->i32{return c::answer()-42;}
)");
    r.write_dependency_record = app.tmp.path / "settings.json";
    app.compile();
    CHECK(app.run().empty());
    r.dependency_record = r.write_dependency_record;
    r.write_dependency_record.reset();
    r.debug_info = true;
    auto second = app.compile();
    CHECK(app.run().empty());
    CHECK(second.analysis.dependencies().modules.size() == 4);
    r.dependency_record.reset();
    r.overlays[r.root] = "module app;import wrapper;fn main()->i32{return c::load()-40;}";
    app.compile();
    CHECK(app.run().empty());
    r.overlays[app.tmp.path / "wrapper.huc0"] = "module wrapper; import middle;";
    Fixture(r).expect(D::err_c_name);
}

TEST(c_shared_interface) {
    test::Program app(OptimizationLevel::O0);
    auto &r = app.request;
    r.overlays[app.tmp.path / "base.huc0"] = R"(module base;
extern "C" {
    struct pair {int x, y;};
    static inline int sum(struct pair p){return p.x+p.y;}
    int twice(int n){return sum((struct pair){n,n});}
})";
    r.overlays[app.tmp.path / "left.huc0"] = R"(module left; pub import base;
extern "C" {int first(void){return twice(7);}})";
    r.overlays[app.tmp.path / "middle.huc0"] = R"(module middle; import base;
pub fn one()->i32{return c::twice(1);})";
    r.overlays[app.tmp.path / "right.huc0"] = R"(module right; pub import base;
extern "C" {int second(void){return twice(13);}})";
    app.source(R"(module app; import left; import middle; import right;
extern "C" {int both(void){return sum((struct pair){first(),second()});}}
fn main()->i32{return c::both()+middle::one()-42;})");
    r.write_dependency_record = app.tmp.path / "graph.json";
    app.compile();
    CHECK(app.run().empty());
    r.dependency_record = r.write_dependency_record;
    r.write_dependency_record.reset();
    app.compile();
    CHECK(app.run().empty());
}

TEST(c_conflicting_link_names) {
    for (auto declaration : {"int hook(void);", "extern _Thread_local int hook;"}) {
        auto source = std::string("extern \"C\" { ") + declaration +
                      " extern int object __asm__(\"hook\"); }";
        Fixture f(source + "fn addr() -> usize { return ptr_as<usize>(&c::object); }");
        f.expect(D::err_c_conflict);
        CHECK(f.diags.all().front().notes.size() == 2);
    }
}

AnalysisRequest imported(std::string a, std::string b, std::string body = "") {
    return {.root = "app.huc0",
            .overlays = {{"app.huc0", "module app; import a; import b; " + body},
                         {"a.huc0", "module a; extern \"C\" {\n" + a + "\n}"},
                         {"b.huc0", "module b; extern \"C\" {\n" + b + "\n}"}}};
}

TEST(c_import_compatibility) {
    Fixture(imported("struct A { int x; };", "struct A { int x; };")).valid();
    Fixture(imported("int f(int left);", "int f(int right);")).valid();
    Fixture(imported("struct A;", "struct A { int x; };", "let size:usize=size_of<c::struct_A>();"))
        .valid();
    auto conflict = [](std::string a, std::string b) {
        Fixture f(imported(a, b));
        f.expect(D::err_c_conflict);
        auto &first = f.diags.all().front();
        CHECK(f.sources.text(first.span) == "import b;");
        CHECK(first.notes.size() >= 2);
    };
    conflict("struct A { int x; };", "struct A { float x; };");
    conflict("struct A;", "enum A { X };");
    conflict("enum A { X };", "union A;");
    conflict("struct A { char c; int x; };", "#pragma pack(1)\nstruct A { char c; int x; };");
    conflict("static int id;", "static int id;");
    conflict("extern int id;", "extern unsigned id;");
    conflict("int f(int);", "int f(unsigned);");
    conflict("enum { A=1 };", "enum { A=2 };");
}

TEST(c_import_record_and_ordinary_name) {
    auto r = imported("typedef struct A {int i;} Item; extern int struct_A;", "", R"(
extern "C" {int take_a(struct A a);}
fn f(v:c::Item)->i32{return c::take_a(v);}
)");
    Fixture(r).valid();
    r.overlays[r.root] += "let n:usize=size_of<c::struct_A>();";
    Fixture(r).expect(D::err_c_tag);
}

TEST(c_import_indirect_conflict) {
    auto r = imported("struct A { unsigned x; };", "struct A { int x; };");
    r.overlays["first.huc0"] = "module first; pub import a;";
    r.overlays["second.huc0"] = "module second; pub import b;";
    r.overlays[r.root] = "module app; import first; import second;";
    Fixture f(r);
    f.expect(D::err_c_conflict);
    CHECK(f.sources.text(f.diags.all().front().span) == "import second;");
    r.overlays["first.huc0"] = "module first; import a;";
    Fixture(r).valid();
    r.overlays["forward.huc0"] = R"(module forward; extern "C" {struct A;})";
    r.overlays[r.root] = "module app; import first; import forward; import second;";
    Fixture hidden(r);
    hidden.expect(D::err_c_conflict);
    // The declaration without a body agrees with both. Show the definitions that do not.
    auto &notes = hidden.diags.all().front().notes;
    CHECK(hidden.sources[notes.at(0).span.file].path.filename() == "a.huc0");
    CHECK(hidden.sources[notes.at(1).span.file].path.filename() == "b.huc0");
}

TEST(c_qualified_alias_layout) {
    std::string first = R"(
extern "C" {
    struct pair { int a; struct node *next; };
    struct node { int v; };
    union field { int value; unsigned int other; };
    int local_only(void);
}
type Pair=c::struct_pair;
type Field=c::union_field;
module lib;
extern "C" {struct pair;}
type Alias=test::Pair*;
fn sum(p:test::Pair*)->i32{return p->a+p->next->v;}
fn bytes()->usize{return size_of<test::Pair>();}
fn step(p:test::Pair*)->test::Pair*{return p+1;}
fn copy_pair(p:test::Pair)->test::Pair{return p;}
fn value(f:test::Field*)->i32{return f->value;}
)";
    Fixture(first + R"(module third;
fn indirect(p:lib::Alias)->i32{return p->next->v;})")
        .valid();
    Fixture(first + "fn same_tag()->usize{return size_of<c::struct_pair>();}")
        .expect(D::err_c_incomplete);
    Fixture(first + "fn unknown()->i32{return c::local_only();}").expect(D::err_c_name);
    Fixture(first + "module third;fn unknown()->usize{return size_of<c::struct_pair>();}")
        .expect(D::err_c_name);
    std::string forward = R"(
extern "C" {struct S;}
type Alias=c::struct_S;
module receiver;
fn opaque(p:test::Alias*)->bool{return p==null;}
)";
    std::string definition = R"(module test;extern "C" {struct S{int n;};}module receiver;)";
    std::string read = "fn read(p:test::Alias*)->i32{return p->n;}";
    Fixture(forward + read + definition).expect(D::err_c_incomplete);
    Fixture(forward + definition + read).valid();
}

TEST(c_import_incomplete_view) {
    auto r =
        imported("struct A { int x; };", "struct A;", "fn f(v:c::struct_A*)->i32{return v->x;}");
    r.overlays["private_a.huc0"] = "module private_a; import a;";
    r.overlays[r.root] =
        "module app; import private_a; import b; let n:usize=size_of<c::struct_A>();";
    Fixture(r).expect(D::err_c_incomplete);
    r.overlays["private_a.huc0"] = "module private_a; pub import a;";
    Fixture(r).valid();
}

TEST(c_import_headers) {
    for (auto header : {"stdio.h", "stdlib.h", "netinet/in.h"}) {
        auto include = std::string("#include <") + header + ">";
        Fixture(imported(include, include)).valid();
    }
    auto r = imported("#define TYPE int\n#include \"common.h\"",
                      "#define TYPE float\n#include \"common.h\"");
    r.overlays["common.h"] = "struct V { TYPE x; };\n";
    Fixture(r).expect(D::err_c_conflict);
}

TEST(c_import_macros) {
    Fixture(imported("#define COUNT 3", "#define COUNT 4")).valid();
    Fixture(imported("#define COUNT 3", "#define COUNT 4", R"(extern "C" { int total = COUNT; })"))
        .expect(D::err_c_macro_conflict);
    Fixture(imported("#define COUNT 3", "", R"(extern "C" {
#define COUNT 4
})"))
        .expect(D::err_c_macro_conflict);
    Fixture(imported("#define COUNT 3", "", R"(extern "C" {
#undef COUNT
#define COUNT 4
})"))
        .valid();
    Fixture macro(imported("#define COUNT 3", "", "let n:i32=c::COUNT;"));
    macro.expect(D::err_c_name);
    CHECK(macro.diags.all().front().notes.at(0).id == D::note_c_macro);
}

TEST(c_import_static_ownership) {
    Fixture(imported("static int x;", "", "fn f()->i32{return c::x;}"))
        .expect(D::err_c_static_owner);
    Fixture(imported("static int x;", "", R"(extern "C" {int get(void){return x;}})")).valid();
    Fixture(imported("static int f(void);", "", R"(fn f()->i32{return c::f();})"))
        .expect(D::err_c_static_owner);
    Fixture(R"(extern "C" {static int f(void);} fn get()->i32{return c::f();})")
        .expect(D::err_c_static_definition);
}

TEST(c_exports_checked) {
    std::string fn = "fn [callconv(c),export] app_f(x:i32)->i32{return x;}";
    Fixture(R"(extern "C" { int app_f(int); })" + fn).valid();
    Fixture(R"(extern "C" { int app_f(unsigned); })" + fn).expect(D::err_c_prototype);
    Fixture(R"(extern "C" { int app_f(int n){return n;} })" + fn).expect(D::err_export);
    Fixture(R"(extern "C" { int alternate(double) __asm__("app_f"); })" + fn)
        .expect(D::err_c_prototype);
    Fixture(R"(extern "C" { int app_f(int, ...); })" + fn).expect(D::err_c_prototype);
    Fixture(R"(extern "C" { int app_f; })" + fn).expect(D::err_export);
    Fixture("fn [callconv(c),export] restrict()->void{}").expect(D::err_export);
    Fixture("fn [callconv(c),export] union()->void{}").expect(D::err_reserved_name);
    Fixture(R"(extern "C" {void register_fn(int (*p)(int));}
        fn plain(x:i32)->i32{return x;}
        fn work()->void{c::register_fn(plain);})")
        .expect(D::err_c_callback);
}

TEST(c_import_compatible_use) {
    for (auto level : {OptimizationLevel::O0, OptimizationLevel::O2}) {
        test::Program app(level);
        app.source(R"(module app; import a; import b;
fn main()->i32 {
    let mut value:c::struct_Node;
    value.id=42;
    return a::read(&value) + b::read(&value) - 84;
})");
        for (auto name : {"a", "b"}) {
            app.request.overlays[app.tmp.path / (std::string(name) + ".huc0")] =
                std::string("module ") + name + R"(;
extern "C" { struct Node {int id; struct Node *next;}; }
pub fn read(n:c::struct_Node*)->i32{return n->id;})";
        }
        app.compile();
        CHECK(app.run().empty());
    }
}
} // namespace

// A later C block can use a record of an import without declaring it again.
TEST(c_import_record_identity) {
    const std::string one = R"(module one;
extern "C" {
    struct Pair {int a;};
    struct Opaque;
    union Mix {int i; float f;};
    typedef struct Box {struct Pair in; struct Pair *at;} Box;
    typedef struct {int n;} Named;
    static inline struct Pair make(void){return (struct Pair){1};}
    static inline struct Opaque *none(void){return 0;}
    static inline union Mix mix(void){return (union Mix){.i=5};}
    static inline Box box(void){return (Box){{2},0};}
    static inline Named named(void){return (Named){4};}
}
pub fn pair()->c::struct_Pair{return c::make();}
pub fn opaque()->mut c::struct_Opaque*{return c::none();}
pub fn mixed()->c::union_Mix{return c::mix();}
pub fn boxed()->c::Box{return c::box();}
pub fn called()->c::Named{return c::named();}
)";
    const std::string uses = R"(
extern "C" {
    struct Outer {struct Pair p;};
    static inline int value(struct Pair p){return p.a;}
    static inline int total(const struct Pair *p,int n){
        int sum=0; for(int i=0;i<n;++i) sum+=p[i].a; return sum;
    }
    static inline int empty(struct Opaque *p){return p==0;}
    static inline int whole(union Mix m){return m.i;}
    static inline int inner(Box b){return b.in.a+(b.at==0);}
    static inline int count(Named n){return n.n;}
    static inline struct Outer wrap(struct Pair p){return (struct Outer){p};}
}
fn main()->i32{
    let p:c::struct_Pair=one::pair();
    let all:c::struct_Pair[2]=[p,one::pair()];
    let o:c::struct_Outer=c::wrap(p);
    return c::value(p)+c::total(&all[0],2)+c::empty(one::opaque())+c::whole(one::mixed())+
           c::inner(one::boxed())+c::count(one::called())+o.p.a-17;
}
)";
    for (auto through : {"import one;", "import two;"}) {
        test::Program app(OptimizationLevel::O0);
        app.request.overlays[app.tmp.path / "one.huc0"] = one;
        app.request.overlays[app.tmp.path / "two.huc0"] = "module two;pub import one;";
        app.source(std::string("module app;") + through + uses);
        app.compile();
        CHECK(app.run().empty());
    }
}

TEST(c_block_boundary) {
    test::Fixture(R"(extern "C" {int variable} extern "C" {;})").expect(huc::D::err_c_block);
    test::Fixture(R"(extern "C" {int f(void)} extern "C" {;})").expect(huc::D::err_c_block);
    test::Fixture(R"(extern "C" {int x;} extern "C" {int y;})").valid();
}

TEST(c_import_internal_copies) {
    using namespace huc;
    for (auto level : {OptimizationLevel::O0, OptimizationLevel::O2}) {
        test::Program app(level);
        app.request.overlays[app.tmp.path / "counter.huc0"] = R"(module counter;
extern "C" {
    static int count;
    static inline int next(void) { return ++count; }
    static int from_owner(void) { return next(); }
}
pub fn by_name()->i32{return c::next();}
pub fn by_call()->i32{return c::from_owner();}
pub fn current()->i32{return c::count;})";
        app.source(R"(module app;
import counter;
extern "C" { static int from_importer(void) { return next(); } }
fn main()->i32 {
    if (counter::by_name()!=1 || counter::by_call()!=2) {return 1;}
    if (c::from_importer()!=1 || c::from_importer()!=2) {return 2;}
    if (counter::current()!=2 || counter::by_name()!=3) {return 3;}
    return 0;
})");
        app.compile();
        CHECK(app.run().empty());
    }
}

TEST(c_import_external_identity) {
    using namespace huc;
    for (auto level : {OptimizationLevel::O0, OptimizationLevel::O2}) {
        test::Program app(level);
        app.request.overlays[app.tmp.path / "symbols.huc0"] = R"(module symbols;
extern "C" {
    int initial=40;
    int tentative;
    extern inline int plus_one(int n){return n+1;}
    inline int decrement(int n){return n-1;}
    extern int decrement(int);
    void update(void){tentative=plus_one(initial);}
}
pub fn one()->fn [callconv(c)] (i32)->i32{return c::plus_one;}
pub fn before()->fn [callconv(c)] (i32)->i32{return c::decrement;}
pub fn count()->mut i32*{return &c::tentative;})";
        app.source(R"(module app;
import symbols;
extern "C" {
    static int increment(void) {return ++tentative;}
    static int (*address(void))(int) {return &plus_one;}
}
fn main()->i32 {
    c::update();
    if (symbols::count()!=&c::tentative || c::tentative!=41) {return 1;}
    if (c::increment()!=42 || *symbols::count()!=42) {return 2;}
    if (symbols::one()!=c::plus_one || c::address()!=symbols::one()) {return 3;}
    if (symbols::before()!=c::decrement || c::decrement(43)!=42) {return 4;}
    return 0;
})");
        app.compile();
        CHECK(app.run().empty());
    }
}

TEST(c_import_link_names) {
    using namespace huc;
    for (auto level : {OptimizationLevel::O0, OptimizationLevel::O2}) {
        test::Program app(level);
        app.source(R"(module root;
import first;
import second;
fn main()->i32{return first::read()+second::read()-42;})");
        for (auto [name, constant] : {std::pair{"first", 17}, std::pair{"second", 25}}) {
            std::string id = name;
            app.request.overlays[app.tmp.path / (id + ".huc0")] =
                "module " + id + "; import " + id +
                "_c as lib; pub fn read()->i32{return lib::call();}";
            app.request.overlays[app.tmp.path / (id + "_c.huc0")] =
                "module " + id + "_c; extern \"C\" { int same(void) __asm__(\"" + id +
                "\"); int same(void){return " + std::to_string(constant) +
                ";}} pub fn call()->i32{return c::same();}";
        }
        app.compile();
        CHECK(app.run().empty());
    }
}

TEST(c_declaration_history) {
    using namespace huc;
    test::Fixture(R"(extern "C" {struct Node;}
type Node = c::struct_Node;
extern "C" {struct Node {int value;};}
fn read(n:Node*)->i32{return n->value;})")
        .valid();
    test::Fixture(R"(extern "C" {struct Node;}
type Node = c::struct_Node;
fn read(n:Node*)->i32{return n->value;}
extern "C" {struct Node {int value;};})")
        .expect(D::err_c_incomplete);
    test::Fixture(R"(extern "C" {int f(void){struct Local {int x;};return 1;}}
fn read()->usize{return size_of<c::struct_Local>();})")
        .expect(D::err_c_name);
    test::Fixture(R"(extern "C" {int f(void) __attribute__((returns_twice));}
fn test()->i32{return c::f();})")
        .expect(D::err_c_returns_twice);
    test::Fixture(R"(extern "C" {static int f(void);}
fn test()->i32{return c::f();}
extern "C" {static int f(void){return 42;}})")
        .valid();
}

TEST(c_import_private_definitions) {
    using namespace huc;
    for (auto level : {OptimizationLevel::O0, OptimizationLevel::O2}) {
        test::Program app(level);
        app.request.overlays[app.tmp.path / "a.huc0"] = R"(module a;
extern "C" { int same(void) __asm__("a1"); int same(void){return 17;} })";
        app.request.overlays[app.tmp.path / "b.huc0"] = R"(module b;
extern "C" { int same(void) __asm__("a2"); int same(void){return 25;} })";
        app.request.overlays[app.tmp.path / "left.huc0"] = R"(module left; import a;
extern "C" { int left(void) {return same();} })";
        app.request.overlays[app.tmp.path / "right.huc0"] = R"(module right; import b;
extern "C" { int right(void) {return same();} })";
        app.source(R"(module app; import left; import right;
extern "C" { int sum(void) {return left()+right();} }
fn main()->i32{return c::sum()-42;})");
        app.compile();
        CHECK(app.run().empty());
    }
}

TEST(c_import_header_configuration) {
    auto modules =
        imported("#define VALUE 17\n#include \"same.h\"", "#define VALUE 19\n#include \"same.h\"");
    for (auto declaration :
         {"static inline int word(void) { return VALUE; }", "static int word = VALUE;"}) {
        modules.overlays["same.h"] = declaration;
        test::Fixture(modules).expect(huc::D::err_c_conflict);
        auto same = modules;
        same.overlays["b.huc0"] =
            "module b; extern \"C\" {\n#define VALUE 17\n#include \"same.h\"\n}";
        test::Fixture(same).valid();
    }
}

TEST(c_import_visibility) {
    using namespace huc;
    AnalysisRequest request{.root = "app.huc0",
                            .overlays = {{"api.huc0", R"(module api; extern "C" {
#define VALUE 41
int declared(void);
})"},
                                         {"wrapper.huc0", "module wrapper; import api;"},
                                         {"app.huc0", R"(module app; import wrapper;
fn use()->i32{return c::declared();})"}}};
    test::Fixture(request).expect(D::err_c_name);
    request.overlays[request.root] = R"(module app; import wrapper;
extern "C" {
#ifdef VALUE
#error private macro escaped
#endif
})";
    test::Fixture(request).valid();
    request.overlays["wrapper.huc0"] = "module wrapper; pub import api;";
    request.overlays[request.root] = R"(module app; import wrapper;
extern "C" {int f(void){return VALUE+declared();}}
fn use()->i32{return c::declared();})";
    test::Fixture(request).valid();
    request.overlays[request.root] = R"(module app; import wrapper;
extern "C" {
#include "uses-module.h"
})";
    request.overlays["uses-module.h"] = "#pragma clang module import HUC_0\n";
    test::Fixture(request).expect(D::err_c_module_import);
}

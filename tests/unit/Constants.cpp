#include "support/Fixture.h"
#include "support/Programs.h"

namespace {
using namespace huc;
using test::Fixture;
constexpr const char *entry = " fn main()->i32{return 0;}";
TEST(global_data_without_entry) {
    auto src = test::read(HUC_TEST_ROOT "/tests/execute/constant-data.huc0");
    src.resize(src.find("fn main()"));
    // Force the pointers and data to remain observable to an external caller.
    src += R"(
fn [export, callconv(c)] resolve(i: usize) -> usize {
    if (i == 0) { return ptr_as<usize>(row); }
    if (i == 1) { return ptr_as<usize>(cell); }
    if (i == 2) { return ptr_as<usize>(end); }
    if (i == 3) { return ptr_as<usize>(ring[0].next); }
    if (i == 4) { return handlers[0].code; }
    if (i == 5) { return ptr_as<usize>(returned); }
    return ptr_as<usize>(sentinel.next);
})";
    for (auto opt : {OptimizationLevel::O0, OptimizationLevel::O2}) {
        test::Program library(opt);
        library.request.require_entry = false;
        library.source(src);
        auto ir = test::read(*library.compile().find(ArtifactKind::IR));
        CHECK(ir.find("__huc.startup") == ir.npos);
        CHECK(ir.find("@llvm.global_ctors") == ir.npos);
        CHECK(ir.find("__huc.shutdown") == ir.npos);
        CHECK(ir.find("define") != ir.npos);
        CHECK(ir.find("@resolve(") != ir.npos);
    }
}
TEST(global_startup_boundaries) {
    std::string defs = R"(
struct Entry { let mut value: u32; fn [fieldwise] init(&mut self); }
let mut x:u32;
let mut y:u32;
let mut table:Entry[3];
let row:mut Entry* = &table[1];
let i:usize=1;
extern "C" { static _Thread_local int count; }
)";
    for (auto decl :
         {"let page:usize=ptr_as<usize>(&x)>>12;",
          "let mixed:usize=ptr_as<usize>(&x)^ptr_as<usize>(&y);",
          "let narrow:u32=as<u32>(ptr_as<usize>(&x));",
          "let raw:u8[8]=bit_as<u8[8]>(ptr_as<usize>(&x));", "let adjacent:bool=(&x+1)==&y;",
          "let field:mut u32* = &row->value;", "let cell:mut u32* = &table[i].value;",
          "let value:u64=bit_as<u64>(i);", "let ptr:mut i32* = &c::count;"}) {
        Fixture f(defs + decl);
        f.expect(D::err_global_startup);
        Fixture(defs + decl + entry).valid();
    }
    Fixture("let n:i32=n;").expect(D::err_global_self_read);
    Fixture("let n:i32=1+later;let later:i32=0;").expect(D::err_unknown_name);
    Fixture("let n:i32=true?0:later;let later:i32=0;").expect(D::err_unknown_name);
    Fixture("let n:i32=true?0:1/0;").expect(D::err_literal_division);
    Fixture("let n:u32=true?0:1u32<<32;").expect(D::err_literal_shift);
    Fixture("let x:i32=1;let q:mut i32* = &x;").expect(D::err_pointer_conversion);
}
TEST(field_default_globals) {
    // A default that uses `self` when it runs needs startup code.
    auto item = [](std::string value) {
        return "struct S{let id:i32; let x:i32=" + value +
               "; fn get(&self)->i32{return 1;} fn [fieldwise] init(&mut self,id:i32);} "
               "let s:S=S(1);";
    };
    Fixture(item("false ? self.id : 42")).valid();
    Fixture(item("as<i32>(size_of<S>())")).valid();
    for (std::string value : {"self.id", "self.get()", "true ? self.id : 42", "(&self)->id"}) {
        Fixture f(item(value));
        f.expect(D::err_global_startup);
        CHECK(f.sources.text(f.diags.all().front().span) == "self");
        CHECK(f.diags.all().front().detail.ends_with(" of 'self'"));
        Fixture(item(value) + entry).valid();
    }
}
TEST(global_self_links) {
    std::string defs = R"(
struct Node { let next: mut Node*; fn [fieldwise] init(&mut self, next: mut Node*); }
fn which() -> usize { return 1; }
fn choose() -> bool { return true; }
)";
    auto ring = [&](const char *link) {
        return defs + "let mut ring: Node[2] = [Node(" + link + "), Node(&ring[0])];";
    };
    auto runtime = [&](const char *link, std::string first) {
        Fixture library(ring(link));
        library.expect(D::err_global_startup);
        auto &msg = library.diags.all().front();
        CHECK(library.sources.text(msg.span) == first + "()");
        CHECK(msg.detail == "call to '" + first + "'");
        CHECK(library.sources.text(msg.notes.at(0).span) == "ring");
        Fixture(ring(link) + entry).valid();
    };
    runtime("&ring[which()]", "which");
    runtime("&ring[choose() ? which() : 0usize]", "choose");
    runtime("choose() ? &ring[which()] : &ring[0]", "choose");
    Fixture(ring("false ? &ring[which()] : &ring[1]")).valid();
    Fixture(ring("&ring[2]")).valid();
    Fixture(ring("&ring[3]") + entry).expect(D::err_constant_index);
    for (auto read :
         {"ring[0].next", "false ? ring[0].next : &ring[1]", "choose() ? &ring[1] : ring[0].next",
          "&ring[ptr_as<usize>(ring[0].next)]", "&ring[0].next[0]", "&*ring[0].next"}) {
        auto source = ring(read) + entry;
        Fixture f(source);
        f.expect(D::err_global_self_read);
        auto site = f.diags.all().front().span;
        CHECK(f.sources.text(site) == "ring");
        CHECK(f.sources[site.file].buffer->find("ring[0].next") == site.begin);
    }
}
TEST(global_self_reads_through_addresses) {
    std::string node = R"(
struct Node { let next: mut Node*; fn [fieldwise] init(&mut self, next: mut Node*); }
)";
    auto reject = [](const std::string &source, const char *name) {
        for (auto suffix : {"", entry}) {
            Fixture f(source + suffix);
            f.expect(D::err_global_self_read);
            CHECK(f.diags.all().size() == 1);
            auto &msg = f.diags.all().front();
            CHECK(f.sources.text(msg.span) == name);
            CHECK(msg.notes.at(0).id == D::note_declaration);
            CHECK(msg.notes[0].span == f.program.symbols[f.symbol(name)].span);
            CHECK(msg.span.begin > msg.notes[0].span.begin);
        }
    };
    for (auto read :
         {"*&n + 1", "false ? *&n : 1", "(&n)[0]", "volatile_load(&n)", "*as<i32*>(&n)",
          "*ptr_as<i32*>(ptr_as<usize>(&n))", "*(old &n)", "*(&n + 0)", "*(false ? &n : &other)"})
        reject("let other: i32 = 7; let n: i32 = " + std::string(read) + ";", "n");
    reject(node + "let mut ring: Node[2] = [Node((&ring[1])->next), Node(&ring[0])];", "ring");
    reject(node + "let mut ring: Node[2] = [Node(&(&ring[1])->next[0]), Node(&ring[0])];", "ring");
    reject("let mut t: u32[2] = [(&t[0])[1], 5];", "t");

    // Forming another address through the same projections reads no stored value.
    Fixture("let n: usize = ptr_as<usize>(&*&n);").valid();
    Fixture("let t: usize[2] = [ptr_as<usize>(&(&t[0])[1]), 5];").valid();
    Fixture("struct S {let addr: usize; fn [fieldwise] init(&mut self, addr: usize);}"
            "let s: S = S(ptr_as<usize>(&(&s)->addr));")
        .valid();
    Fixture(R"(
let other: i32 = 7;
fn pick(p: i32*) -> i32* { return &other; }
let a: i32 = *pick(&a);
let b: i32 = *(&b != null ? &other : &a);
let c: i32 = *(&other + (ptr_as<usize>(&c) - ptr_as<usize>(&c)));
fn main() -> i32 { return 0; }
)")
        .valid();
}
TEST(runtime_global_choices) {
    std::string defs = R"(
fn next()->i32{return 1;}
let mut x:i32;
let mut y:i32;
let mut a:i32[3];
)";
    for (auto order :
         {"[next(),2147483647i32+1i32,1i32/0i32]", "[2147483647i32+1i32,next(),1i32/0i32]",
          "[2147483647i32+1i32,1i32/0i32,next()]"}) {
        auto decl = defs + "let v:i32[3]=" + order + ";";
        Fixture(decl).expect(D::err_global_startup);
        Fixture(decl + entry).valid();
    }
    for (auto tail : {"", entry}) {
        auto invalid = defs + "let v:i32=(1i32/0i32 == 0)?next():42;" + tail;
        Fixture f(invalid);
        f.expect(D::err_constant_operation);
        CHECK(f.diags.all().size() == 1);
        CHECK(f.sources.text(f.diags.all()[0].span) == "/");
    }
    // Neither arm of a runtime choice needs constant evaluation.
    for (auto arm : {"1i32/0i32", "((1i32/0i32 == 0) ? 1 : 2)"})
        Fixture(defs + "let v:i32=next()==1?42:" + arm + ";" + entry).valid();
}
// C can leave out the length of an array. It ends where its object ends.
TEST(open_array_addresses) {
    std::string defs = "extern \"C\" { struct Message { int n; char data[]; };"
                       "extern struct Message note; extern char area[]; extern int table[]; }";
    Fixture f(defs + "let p: c8* = &c::area[16]; let q: c8* = &c::area[0] + 16;"
                     "let r: i32* = &(&c::table[1])[2]; let s: c8* = &c::note.data[2];");
    f.valid();
    for (auto [name, offset] : {std::pair{"p", 16}, {"q", 16}, {"r", 12}, {"s", 6}})
        CHECK(f.program.initializers.at(f.symbol(name)).bits == uint64_t(offset));
    Fixture(defs + "let p: c8* = &c::area[-1];").expect(D::err_constant_index);
    Fixture(defs + "let p: c8* = &c::area[0] - 1;").expect(D::err_constant_operation);
    Fixture(defs + "let p: c8* = ptr_as<c8*>(ptr_as<usize>(&c::area[0]) - 1usize);")
        .expect(D::err_constant_operation);
    Fixture(defs + "let p: c8* = ptr_as<c8*>(ptr_as<usize>(&c::area[0]) + 16usize);").valid();
    // A flexible member starts after the header. Its upper bound is unknown.
    Fixture(defs + "let p: c8* = &c::note.data[0] - 1;").expect(D::err_constant_operation);
    Fixture(defs + "let p: c8* = &(&c::note.data[1])[-2];").expect(D::err_constant_index);
    Fixture(defs + "let p: c8* = &(&c::note.data[1])[-1];"
                   "let q: c8* = ptr_as<c8*>(&c::note.data) + 1;")
        .valid();
    // An object that C defines can be longer than its type.
    defs = "extern \"C\" { struct Message { int n; char data[]; }; extern struct Message note;"
           "union Any { struct Message m; int n; }; extern union Any any;"
           "struct Tail { int n; union { char raw[]; char a[4]; }; }; extern struct Tail tail;"
           "struct Fixed { int n; char data[4]; }; extern struct Fixed fixed; }";
    Fixture(defs + "let p: c8* = ptr_as<c8*>(&c::note) + 10;"
                   "let q: c8* = &ptr_as<c8*>(&c::any)[10];"
                   "let r: c8* = ptr_as<c8*>(&c::tail) + 10;")
        .valid();
    Fixture(defs + "let p: c8* = ptr_as<c8*>(&c::note) - 1;").expect(D::err_constant_operation);
    Fixture(defs + "let p: c8* = ptr_as<c8*>(&c::fixed) + 10;").expect(D::err_constant_operation);
    // An object of HUC has exactly the size of its type.
    defs += "let mut own: c::struct_Message; let mut raw: u8[8];";
    Fixture(defs + "let p: c8* = &own.data[0];"
                   "let q: c8* = &ptr_as<c::struct_Message*>(&raw[0])->data[4];")
        .valid();
    Fixture(defs + "let p: c8* = &own.data[1];").expect(D::err_constant_index);
    Fixture(defs + "let p: c8* = ptr_as<c8*>(&own) + 5;").expect(D::err_constant_operation);
    Fixture(defs + "let p: c8* = &ptr_as<c::struct_Message*>(&raw[0])->data[5];")
        .expect(D::err_constant_index);
}
TEST(flexible_member_in_a_subobject) {
    std::string defs = R"(
extern "C" {
    struct Message { int size; char data[]; };
    extern struct Message from_c[3];
    struct Pair { struct Message first; int second; };
    extern struct Pair pair;
    struct Two { struct Message first; struct Message last; };
    extern struct Two two;
    struct Mixed { int tag; union { char data[]; char bytes[4]; }; int next; };
    extern struct Mixed mixed;
}
type Message = c::struct_Message;
struct Holder { let mut m: Message; let mut after: i32; fn [fieldwise] init(&mut self); }
struct [base] Base { let mut m: Message; fn [fieldwise] init(&mut self); }
struct Derived : Base { let mut after: i32; fn [fieldwise] init(&mut self); }
struct TwoTails : Base { let mut last: Message; fn [fieldwise] init(&mut self); }
struct Tail { let mut before: i32; let mut m: Message; fn [fieldwise] init(&mut self); }
union Buffer { let mut m: Message; let mut raw: u8[16]; }
let mut holder: Holder;
let mut derived: Derived;
let mut many: Derived[2];
let mut two: TwoTails;
let mut buffers: Buffer[2];
let mut words: i32[8];
let mut rows: Message[3];
)";
    // The outer array permits pointer arithmetic between elements.
    Fixture(defs + "let end: Message* = &rows[0] + 3;"
                   "let first: Message* = &rows[1] - 1;"
                   "let data_end: c8* = &rows[1].data[0];"
                   "let tail: c8* = &c::two.last.data[12];"
                   "let union_end: c8* = &c::mixed.data[4];"
                   "let buffer_end: c8* = &buffers[0].m.data[12];"
                   "let words_end: c8* = &ptr_as<Tail*>(&words[0])->m.data[24];")
        .valid();
    // No element or inline field can borrow storage from its sibling.
    for (auto place : {"rows[0]", "rows[1]", "(&rows[0])[1]", "c::from_c[0]", "holder.m",
                       "derived.m", "c::pair.first", "c::two.first"})
        Fixture(defs + "let p: c8* = &" + place + ".data[1];").expect(D::err_constant_index);
    Fixture(defs + "let p: c8* = &(&rows[0] + 1)->data[1];").expect(D::err_constant_index);
    for (auto member : {"ptr_as<Message*>(&rows[0].size)->data", "as<Base*>(&derived)->m.data",
                        "ptr_as<Base*>(&derived)->m.data", "as<Base*>(&two)->m.data",
                        "ptr_as<Base*>(ptr_as<usize>(&derived))->m.data",
                        "ptr_as<Base*>(ptr_as<u8*>(&derived))->m.data", "two.m.data",
                        "ptr_as<TwoTails*>(&words[0])->m.data"})
        Fixture(defs + "let p: c8* = &" + member + "[1];").expect(D::err_constant_index);
    Fixture(defs + "let p: c8* = &ptr_as<TwoTails*>(&words[0])->last.data[24];").valid();
    Fixture(defs + "let p: i32* = &as<Base*>(&many[2])->m.size;").expect(D::err_constant_operation);
    Fixture(defs + "let p: Derived* = ptr_as<Derived*>(as<Base*>(&many[1])) - 1;").valid();
    Fixture(defs + "let p: c8* = ptr_as<c8*>(&c::pair) + 9;").expect(D::err_constant_operation);
    Fixture(defs + "let p: c8* = &c::mixed.data[5];").expect(D::err_constant_index);
    Fixture(defs + "let p: c8* = &buffers[0].m.data[13];").expect(D::err_constant_index);
    Fixture(defs + "let p: c8* = &ptr_as<Tail*>(&words[0])->m.data[25];")
        .expect(D::err_constant_index);
    // The stride is known, but choosing the row still requires startup.
    auto runtime = defs + "fn choose()->i32{return 1;} let p:c8* = &rows[choose()].data[1];";
    Fixture(runtime).expect(D::err_global_startup);
    Fixture(runtime + entry).valid();
}
TEST(first_field_and_structure) {
    std::string defs = R"(
extern "C" { union Any { int kind; struct { int kind; int rest; } big; }; extern union Any any; }
struct Header { let mut kind: i32; fn [fieldwise] init(&mut self); }
struct Packet { let mut header: Header; let mut size: i32; fn [fieldwise] init(&mut self); }
struct Late { let mut size: i32; let mut header: Header; fn [fieldwise] init(&mut self); }
struct Box { let mut prefix: i64; let mut p: Packet; let mut suffix: i64;
    fn [fieldwise] init(&mut self); }
let mut packet: Packet;
let mut late: Late;
let mut lone: Header;
let mut box: Box;
let mut packets: Packet[3];
)";
    Fixture(defs + "let a: i32* = &ptr_as<Packet*>(&packet.header)->size;"
                   "let b: i32* = &ptr_as<Packet*>(&packet.header.kind)->size;"
                   "let c: i32* = &ptr_as<c::union_Any*>(&c::any.kind)->big.rest;"
                   "let same: bool = ptr_as<Packet*>(&packet.header) == &packet;")
        .valid();
    for (auto place : {"ptr_as<Packet*>(&lone)->size", "ptr_as<Late*>(&late.header)->header",
                       "(ptr_as<Packet*>(&packet.header) + 1)->size"})
        Fixture(defs + "let q: u8* = ptr_as<u8*>(&" + place + ");")
            .expect(D::err_constant_operation);
    for (auto address : {"ptr_as<Packet*>(&box.p.header)", "ptr_as<Packet*>(&box.p.header.kind)",
                         "ptr_as<Packet*>(ptr_as<usize>(&box.p.header.kind))",
                         "ptr_as<Packet*>(ptr_as<Header*>(&box.p.header.kind))"}) {
        Fixture(defs + "let gap: isize = " + address + " - &box.p;").valid();
        for (auto offset : {" - 1", " + 2"})
            Fixture(defs + "let q: Packet* = " + address + offset + ";")
                .expect(D::err_constant_operation);
    }
    Fixture same(defs + "let gap: isize = ptr_as<Header*>(&packet.header.kind) - &packet.header;"
                        "let first: Packet* = ptr_as<Packet*>(&packets[1].header.kind) - 1;"
                        "let end: Packet* = ptr_as<Packet*>(&packets[1].header) + 2;");
    same.valid();
    CHECK(same.program.initializers.at(same.symbol("gap")).bits == 0);
    CHECK(same.program.initializers.at(same.symbol("first")).bits == 0);
    CHECK(same.program.initializers.at(same.symbol("end")).bits == 24);
}
TEST(pointer_cast_bounds) {
    std::string defs = R"(
extern "C" {
    struct Small { int kind; };
    struct Wide { int kind; int more; };
    union Any { struct Small small; struct Wide wide; };
    extern union Any any;
    struct List { int count; struct Wide items[]; };
    extern struct List list;
}
type Wide = c::struct_Wide;
struct Header { let mut kind: i32; fn [fieldwise] init(&mut self); }
struct Packet { let mut header: Header; let mut size: i32; fn [fieldwise] init(&mut self); }
struct Box { let mut prefix: i64; let mut p: Packet; let mut suffix: i64;
    fn [fieldwise] init(&mut self); }
struct Rows { let mut a: Packet; let mut b: Packet; fn [fieldwise] init(&mut self); }
struct Storage { let mut words: u64[4]; fn [fieldwise] init(&mut self); }
struct Bank { let mut channels: Packet[4]; fn [fieldwise] init(&mut self); }
union Matrix { let mut named: Rows; let mut list: Packet[2]; }
union Reversed { let mut list: Packet[2]; let mut named: Rows; }
let mut packet: Packet;
let mut box: Box;
let mut rows: Rows;
let mut matrix: Matrix;
let mut reversed: Reversed;
let mut grid: i32[3][2];
let mut storage: Storage;
let [align(8)] mut raw: u8[32];
let [align(8)] mut tiny: u8[4];
)";
    Fixture f(defs + R"(
let same: isize = ptr_as<Header*>(&packet) - &packet.header;
let offset: isize = ptr_as<u8*>(&packet.size) - ptr_as<u8*>(&packet);
let back: isize = ptr_as<c8*>(&packet) - ptr_as<c8*>(&packet.size);
let zero: isize = ptr_as<i32*>(&grid) - &grid[0][0];
let flat: i32* = ptr_as<i32*>(&grid) + 5;
let cell: i32* = &(*ptr_as<i32[3][2]*>(&grid[0][0]))[1][0];
let more: i32* = &ptr_as<Wide*>(&c::any.small)->more;
let first: Wide* = ptr_as<Wide*>(&c::list.items[2].kind) - 2;
let plus: Packet* = ptr_as<Packet*>(
    ptr_as<usize>(ptr_as<Packet*>(0usize)) + ptr_as<usize>(&packet));
let minus: Packet* = ptr_as<Packet*>(
    ptr_as<usize>(&packet.size) - ptr_as<usize>(ptr_as<Packet*>(4usize)));
let stored: i32* = &ptr_as<Packet*>(&ptr_as<Packet*>(&storage)->header)->size;
let next: i32* = &ptr_as<Rows*>(&ptr_as<Packet*>(&raw[0])->header)->b.size;
let enclosing: i32* = &ptr_as<Rows*>(
    ptr_as<usize>(&ptr_as<Packet*>(0x1000usize)->size) - offset_of<Packet>(.size))->b.size;
let in_storage: i32* = &ptr_as<Rows*>(
    ptr_as<usize>(&ptr_as<Packet*>(&raw[0])->size) - offset_of<Packet>(.size))->b.size;
let alias: i32* = &ptr_as<Packet*>(
    ptr_as<usize>(&ptr_as<Packet*>(0x1000usize)->header) + 0x2000usize)->size;
let channel: i32* = &ptr_as<Packet*>(
    ptr_as<usize>(&ptr_as<Bank*>(0x1000usize)->channels[1].header) + 0x2000usize)->size;
let second: i32* = &ptr_as<Packet*>(&matrix.list[0].header)[1].size;
let other: i32* = &ptr_as<Packet*>(&reversed.list[0].header)[1].size;
let absolute: i32* = &ptr_as<Packet*>(&ptr_as<Box*>(0x1000usize)->p.header)->size;
)");
    f.valid();
    auto bits = [&](const char *name) { return f.program.initializers.at(f.symbol(name)).bits; };
    CHECK(bits("same") == 0);
    CHECK(bits("offset") == 4);
    CHECK(bits("back") == uint64_t(-4));
    CHECK(bits("zero") == 0);
    CHECK(bits("flat") == 20);
    CHECK(bits("cell") == 12);
    CHECK(bits("more") == 4);
    CHECK(bits("first") == 4);
    CHECK(bits("plus") == 0);
    CHECK(bits("minus") == 0);
    CHECK(bits("stored") == 4);
    CHECK(bits("next") == 12);
    CHECK(bits("enclosing") == 0x100c);
    CHECK(bits("in_storage") == 12);
    CHECK(bits("alias") == 0x3004);
    CHECK(bits("channel") == 0x300c);
    CHECK(bits("second") == 12);
    CHECK(bits("other") == 12);
    CHECK(bits("absolute") == 0x100c);
    for (auto decl :
         {"Wide* = ptr_as<Wide*>(&c::list.items[2].kind) - 3", "isize = &grid[1][0] - &grid[0][0]",
          "isize = ptr_as<i32*>(&grid[0]) - &grid[1][0]",
          "isize = &grid[0][0] - ptr_as<i32*>(&grid[1])",
          "i32* = &ptr_as<Packet*>(&box.prefix + 1)->size",
          "i32* = &ptr_as<Packet*>(ptr_as<Rows*>(&tiny[0]))->size",
          "Rows* = ptr_as<Rows*>(ptr_as<usize>(&packet.size) - 4usize)",
          "Rows* = ptr_as<Rows*>(ptr_as<usize>(&box.p.size) - 4usize)",
          "i32* = &ptr_as<Rows*>(&ptr_as<Packet*>(&raw[24])->header)->b.size",
          "i32* = &ptr_as<Packet*>(ptr_as<usize>(&packet.header) + 0x2000usize)->size",
          "Packet* = ptr_as<Packet*>(&rows.a.header) + 2",
          "i32* = &(*ptr_as<i32[3]*>(&grid[0][3]))[0]"})
        Fixture(defs + "let g: " + decl + ";").expect(D::err_constant_operation);
}
TEST(enclosing_object_from_field_offset) {
    std::string defs = R"(
struct [base] Base { let mut tag: i32; fn [fieldwise] init(&mut self); }
struct Node : Base { let mut value: i32; fn [fieldwise] init(&mut self); }
struct Other { let mut tag: i32; let mut value: i32; fn [fieldwise] init(&mut self); }
struct Box { let mut prefix: i64; let mut node: Node; let mut suffix: i64;
    fn [fieldwise] init(&mut self); }
let mut node: Node;
let mut box: Box;
let mut list: Node[3];
let mut other: Other;
)";
    auto owner = [](std::string field) {
        return "ptr_as<Node*>(ptr_as<usize>(&" + field + ") - offset_of<Node>(.value))";
    };
    Fixture f(defs + "let first: i32* = &" + owner("node.value") + "->tag;" +
              "let nested: isize = " + owner("box.node.value") + " - &box.node;" +
              "let base: i32* = &as<Base*>(" + owner("list[1].value") + ")->tag;" +
              "let head: Node* = " + owner("list[1].value") + " - 1;" +
              "let end: Node* = " + owner("list[1].value") + " + 2;");
    f.valid();
    CHECK(f.program.initializers.at(f.symbol("first")).bits == 0);
    CHECK(f.program.initializers.at(f.symbol("nested")).bits == 0);
    CHECK(f.program.initializers.at(f.symbol("base")).bits == 8);
    CHECK(f.program.initializers.at(f.symbol("head")).bits == 0);
    CHECK(f.program.initializers.at(f.symbol("end")).bits == 24);
    // The wrong subtraction can land on a real Node in a different element.
    std::string previous = "ptr_as<Node*>(ptr_as<usize>(&list[1].value) - 12usize)";
    Fixture(defs + "let p: Node* = " + previous + ";" + entry).expect(D::err_constant_operation);
    Fixture(defs + "let p: Node* = false ? " + previous + " : null;").valid();
    Fixture(defs + "fn choose() -> bool {return false;} let p: Node* = choose() ? " + previous +
            " : null;" + entry)
        .valid();
    Fixture(defs + "let end: Node* = ptr_as<Node*>(ptr_as<usize>(&list[0]) + 24usize);").valid();
    Fixture(defs + "let tagged: Node* = ptr_as<Node*>(ptr_as<usize>(&node) + 1usize);").valid();
    Fixture(defs + "let past: Node* = ptr_as<Node*>(ptr_as<usize>(&list[0]) + 32usize);")
        .expect(D::err_constant_operation);
    Fixture(defs + "let before: Node* = ptr_as<Node*>(ptr_as<usize>(&node.value) - 5usize);")
        .expect(D::err_constant_operation);
    Fixture(defs + "let wrong: Node* = " + owner("other.value") + ";")
        .expect(D::err_constant_operation);
    Fixture(defs + "let earlier: Node* = ptr_as<Node*>("
                   "ptr_as<usize>(&ptr_as<Node*>(ptr_as<u8*>(&list[0]))[1].value) - 12usize);")
        .expect(D::err_constant_operation);
    for (auto address : {owner("other.value"), owner("box.node.value") + " + 2",
                         owner("list[1].value") + " + 3", previous, "as<Base*>(" + previous + ")",
                         std::string("ptr_as<Node*>(ptr_as<usize>(&box.node.value) - 8usize)"),
                         std::string("ptr_as<Node*>(&node.value - 1)")})
        Fixture(defs + "let g: i32* = &(" + address + ")->tag;").expect(D::err_constant_operation);
    for (auto difference : {previous + " - &list[2]", "&list[2] - " + previous})
        Fixture(defs + "let g: isize = " + difference + ";").expect(D::err_constant_operation);
}
TEST(symbolic_integer_addresses) {
    std::string objects = "let mut x:i32;let mut y:i32;";
    Fixture(objects + "let distinct:bool=ptr_as<usize>(&x)!=ptr_as<usize>(&y);"
                      "let nonzero:bool=ptr_as<usize>(&x)!=0;")
        .valid();
    Fixture(objects + "let adjacent:bool=ptr_as<usize>(&x+1)==ptr_as<usize>(&y);")
        .expect(D::err_global_startup);
    Fixture(objects + "let order:bool=ptr_as<usize>(&x)<ptr_as<usize>(&y);")
        .expect(D::err_global_startup);
    Fixture(objects + "let invalid:i32* = ptr_as<i32*>(ptr_as<usize>(&x)+8usize)-1;")
        .expect(D::err_constant_operation);
}
TEST(function_integer_addresses) {
    std::string defs = "type F = fn() -> i32; let mut x: i32; fn one() -> i32 { return 1; }"
                       "fn two() -> i32 { return 2; } extern \"C\" { int three(void); }";
    for (auto decl :
         {"let a: usize = ptr_as<usize>(one);", "let a: usize = ptr_as<usize>(c::three) - 4usize;",
          "let a: F = ptr_as<F>(ptr_as<usize>(one) + 1usize - 1usize);",
          "let a: u8* = ptr_as<u8*>(ptr_as<usize>(one));",
          "let a: bool = ptr_as<usize>(one) != 0usize;",
          "let a: bool = ptr_as<usize>(one) == ptr_as<usize>(two);",
          "let a: bool = ptr_as<usize>(one) == ptr_as<usize>(&x);",
          "let a: usize = ptr_as<usize>(one) - ptr_as<usize>(one);"})
        Fixture(defs + decl).valid();
    // These need the final address, or the size of a function.
    for (auto decl : {"let a: usize = ptr_as<usize>(one) & 4095usize;",
                      "let a: u32 = as<u32>(ptr_as<usize>(one));",
                      "let a: F = ptr_as<F>(ptr_as<usize>(one) + 1usize);",
                      "let a: F = ptr_as<F>(ptr_as<usize>(&x));",
                      "let a: bool = ptr_as<usize>(one) + 1usize == ptr_as<usize>(two);",
                      "let a: bool = !ptr_as<u8*>(ptr_as<usize>(one) + 1usize);",
                      "let a: bool = ptr_as<u8*>(ptr_as<usize>(one) + 1usize) == null;",
                      "let a: bool = ptr_as<usize>(one) == ptr_as<usize>(&x + 1);",
                      "let a: usize = ptr_as<usize>(one) - ptr_as<usize>(two);"}) {
        Fixture(defs + decl).expect(D::err_global_startup);
        Fixture(defs + decl + entry).valid();
    }
}
TEST(weak_symbol_addresses) {
    std::string defs = "extern \"C\" { __attribute__((weak)) int hook(void); int strong(void);"
                       "extern int value[4] __attribute__((weak)); extern int later;\n"
                       "#pragma weak later\n"
                       "__attribute__((weak)) int defined(void) { return 1; }"
                       "int common __attribute__((weak)); }"
                       "type F = fn [callconv(c)] () -> i32;";
    for (auto decl :
         {"let a: F = c::hook;", "let a: usize = ptr_as<usize>(c::hook) + 1usize;",
          "let a: mut i32* = &c::value[2];", "let a: bool = c::hook == c::hook;",
          "let a: bool = &c::value[1] < &c::value[2];", "let a: bool = false && &c::later;",
          "let a: bool = c::defined != null && &c::common;", "let a: bool = c::strong != null;"})
        Fixture(defs + decl).valid();
    for (auto decl :
         {"let a: bool = c::hook != null;", "let a: bool = null == &c::later;",
          "let a: bool = c::hook == c::strong;",
          "let a: bool = ptr_as<usize>(&c::later) == 0usize;", "let a: i32 = &c::value[0] ? 1 : 2;",
          "let a: bool = !&c::later;", "let a: bool = true && &c::later;",
          "let a: F = c::hook != null ? c::hook : c::strong;"}) {
        Fixture(defs + decl).expect(D::err_global_startup);
        Fixture(defs + decl + entry).valid();
    }
    const std::string tls = R"(extern "C" { extern _Thread_local int w __attribute__((weak)); })";
    Fixture(tls).valid(); // An unused C declaration is harmless.
    Fixture(tls + "fn has() -> bool { return &c::w != null; }").expect(D::err_unsupported);
    // A static weakref is an alias for a target that may have no definition.
    const std::string refs = R"(extern "C" {
        static int fn_ref(void) __attribute__((weakref("hook")));
        static int obj_ref __attribute__((weakref("value")));
    })";
    Fixture(refs).valid();
    Fixture(refs + "let absent: bool = &c::obj_ref == null;").expect(D::err_unsupported);
    Fixture(refs + "let absent: bool = c::fn_ref == null;").expect(D::err_unsupported);
}
TEST(constant_link_names) {
    Fixture f(R"(
extern "C" {
    int one(void);
    int alternate(void) __asm__("one");
    extern int x;
    extern int y __asm__("x");
}
fn [export, callconv(c)] one() -> i32 { return 1; }
let same: bool = one == c::one;
let same_code: bool = ptr_as<usize>(one) == ptr_as<usize>(c::alternate);
let same_object: bool = &c::x == &c::y;
)");
    f.valid();
    for (auto name : {"same", "same_code", "same_object"})
        CHECK(f.program.initializers.at(f.symbol(name)).bits == 1);
    // Two different link names can share an address through a weak alias.
    Fixture(R"(
extern "C" {
    int one(void) { return 1; }
    #pragma weak other=one
}
let same: bool = c::other == c::one;
)")
        .expect(D::err_global_startup);
}
TEST(global_string_addresses) {
    Fixture(R"(
let same: bool = &"abc"[1] == &"a" "bc"[1];
let different: bool = &"abc"[0] != &"abc"[1];
let present: bool = "abc" != null;
let skipped: bool = true || &"abc"[1] == "bc";
)")
        .valid();
    for (auto expr :
         {R"(&"abc"[1] == &"bc"[0])", R"("bc" != "abc" + 1)",
          R"(ptr_as<usize>("abc") + 1usize == ptr_as<usize>("bc"))", R"("left" != "right")"}) {
        Fixture f("let result: bool = " + std::string(expr) + ";");
        f.expect(D::err_global_startup);
        auto op = f.sources.text(f.diags.all().front().span);
        CHECK(op == "==" || op == "!=");
    }
    for (auto decl :
         {R"(let before: bool = &"abc"[1] < "bc";)", R"(let gap: isize = &"abc"[1] - "bc";)"}) {
        Fixture(decl).expect(D::err_constant_operation);
        Fixture(std::string(decl) + entry).expect(D::err_constant_operation);
    }
    for (auto decl : {R"(let before: bool = ptr_as<usize>(&"abc"[1]) < ptr_as<usize>("bc");)",
                      R"(let gap: usize = ptr_as<usize>(&"abc"[1]) - ptr_as<usize>("bc");)"}) {
        Fixture(decl).expect(D::err_global_startup);
        Fixture(std::string(decl) + entry).valid();
    }
}
TEST(linked_string_addresses) {
    for (auto level : {OptimizationLevel::O0, OptimizationLevel::O2}) {
        test::Program p(level);
        p.source(R"(module strings;
let tail: bool = &"abc"[1] == &"bc"[0];
let separate: bool = "bc" != "abc" + 1;
let selected: i32 = ptr_as<usize>("abc") + 1usize == ptr_as<usize>("bc") ? 1 : 2;
let before: bool = ptr_as<usize>(&"abc"[1]) < ptr_as<usize>("bc");
let gap: usize = ptr_as<usize>(&"abc"[1]) - ptr_as<usize>("bc");
let saved: c8* = "a" "bc";
fn [noinline, export, callconv(c)] equal(a: c8*, b: c8*) -> bool { return a == b; }
fn [noinline, export, callconv(c)] bits(p: c8*) -> usize { return ptr_as<usize>(p); }
fn main() -> i32 {
    let actual: bool = equal(&"abc"[1], "bc");
    if (tail != actual || separate == actual) { return 1; }
    if (selected != (actual ? 1 : 2)) { return 2; }
    if (!equal(saved, "abc")) { return 3; }
    let a: usize = bits(&"abc"[1]);
    let b: usize = bits("bc");
    if (before != (a < b) || gap != a - b) { return 4; }
    return 0;
}
)");
        p.compile();
        // Both links must preserve the same observations within one executable.
        CHECK(p.run().empty());
        p.options.libraries.push_back("-Wl,-O2");
        CHECK(p.run().empty());
    }
}
TEST(global_address_bitfield) {
    Fixture(R"(
let mut x: i32;
struct Half {
    let [bits(32)] address: usize;
    fn [fieldwise] init(&mut self, address: usize);
}
let h: Half = Half(ptr_as<usize>(&x));
)")
        .expect(D::err_global_startup);
}
TEST(global_pointer_projections) {
    std::string defs = "let [align(8)] mut data:u8[16];";
    Fixture(defs + "let raw:i64* = ptr_as<i64*>(&data[1]);").valid();
    Fixture(defs + "let ok:i64* = &*ptr_as<i64*>(&data[8]);").valid();
    Fixture(defs + "let bad:i64* = &*ptr_as<i64*>(&data[1]);").expect(D::err_constant_operation);
    Fixture(defs + "let bad:i64* = &ptr_as<i64*>(&data[1])[0];").expect(D::err_constant_operation);
    Fixture(defs + "let bad:i64* = &*ptr_as<i64*>(&data[16]);").expect(D::err_constant_operation);
    Fixture(defs + "let bad:i64* = &*as<i64*>(null);").expect(D::err_constant_operation);
}
TEST(global_numeric_conversions) {
    for (auto n : {"1e200f32", "0x1.ffffffp127f32", "1e400f64"})
        Fixture("let n:f64=" + std::string(n) + ";").expect(D::err_literal_range);
    Fixture("let n:f32=0.1f64;").expect(D::err_type_mismatch);
    Fixture("let n:f32=1e200;").expect(D::err_literal_range);
    Fixture("let n:f64=1e400;").expect(D::err_literal_range);
    Fixture("let n:f32=0x1.fffffe8p127;").valid();
    Fixture("let n:f32=0x1.fffffep127f32*2.0f32;").valid();
    Fixture("let n:i64=as<i64>(-0x1p63);").valid();
    Fixture("let n:i64=as<i64>(0x1p63);").expect(D::err_constant_conversion);
    Fixture("let n:u64=as<u64>(0x1p64);").expect(D::err_constant_conversion);
    Fixture("let n:u8=as<u8>(-1.0);").expect(D::err_constant_conversion);
    Fixture("let n:i8=-as<i8>(128);").expect(D::err_constant_operation);
    Fixture("let n:i8=as<i8>(128)/-1i8;").expect(D::err_constant_operation);
}
} // namespace

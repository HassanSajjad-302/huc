#include "support/Fixture.h"

namespace {
using namespace huc;
using test::Fixture;

const std::string types = R"(
struct Item {
    let mut n: i32;
    fn [fieldwise] init(&mut self, n: i32);
    fn drop(&mut self) -> void {}
}
struct Pair {
    let mut a: Item;
    let mut b: Item;
    fn [fieldwise] init(&mut self, a: Item, b: Item);
    fn read(&self) -> i32 { return self.a.n; }
}
struct Outer { let mut pair: Pair; }
fn eat(x: Item) -> void {}
fn consume(x: Pair) -> i32 { return 1; }
fn entire(x: Outer) -> i32 { return 2; }
fn repair(p: mut Item*) -> void { init_at(p, Item(7)); }
fn die(x: i32) -> never { for (;;) {} }
let mut saved: mut Item*;
fn restore(x: Item) -> void { init_at(saved, Item(9)); }
)";

std::string function(std::string body) {
    return types + "fn f(mut x: Outer, b: bool, p: mut Pair*, mut i: usize) -> void {" + body + "}";
}

TEST(lifetime_direct_parts) {
    for (auto rhs : {"consume(x.pair)", "entire(x)"})
        Fixture(function(std::string("x.pair.a.n = ") + rhs + ";")).expect(D::err_destination_root);
    Fixture(function("eat(x.pair.a); x.pair.b.n = 1; x.pair.a = Item(4); x.pair.read();")).valid();
    Fixture(function("eat(x.pair.a); let buf: Pair* = &x.pair;")).expect(D::err_partial_object);
    Fixture(function("if (b) { eat(x.pair.a); } x.pair.a.n;")).expect(D::err_inactive_root);
    Fixture(function("if (b) { eat(x.pair.a); } x.pair.read();")).expect(D::err_partial_object);
    Fixture(function("drop x.pair.a; x.pair = Pair(Item(1),Item(2)); x.pair.read();")).valid();
    Fixture(function("let slot: mut Item* = &x.pair.a; x.pair.a.[active] = false;"
                     "x.pair.a = Item(slot->n);"))
        .expect(D::err_empty_slot);
    // The default runs in a generated body, but it moves out of self too.
    Fixture(types + "struct Late { let mut a: Item; let mut b: Item = self.a;"
                    "fn [fieldwise] init(&mut self, a: Item); }")
        .expect(D::err_partial_object);
}

TEST(lifetime_cleanup_notes) {
    auto check = [](std::string body, D error, D cause, std::string_view source,
                    std::string_view branch = {}) {
        Fixture f(function(body));
        f.expect(error);
        auto &notes = f.diags.all().front().notes;
        CHECK(notes.at(0).id == cause);
        CHECK(f.sources.text(notes[0].span) == source);
        if (!branch.empty()) {
            CHECK(notes.at(1).id == D::note_branch);
            CHECK(f.sources.text(notes[1].span) == branch);
        } else {
            CHECK(notes.at(1).id == D::note_declaration);
        }
    };
    check("x.[active] = false; drop x;", D::err_inactive_root, D::note_active_flag,
          "x.[active] = false");
    check("let [noinit] mut n: i32; n = 1; n.[active] = false; n;", D::err_inactive_root,
          D::note_active_flag, "n.[active] = false");
    check("x.pair.a.[active] = false; x.pair.read();", D::err_partial_object, D::note_active_flag,
          "x.pair.a.[active] = false");
    check("drop x; drop x;", D::err_inactive_root, D::note_ended, "drop x;");

    // A later, unrelated branch can be closer to the use than the cause.
    check("if (b) { eat(x.pair.a); } if (i == 0) { i += 1; } x.pair.read();", D::err_partial_object,
          D::note_moved, "x.pair.a", "b");
    check("switch (b) { case true { x.[active] = false; } else {} } "
          "if (i == 0) { i += 1; } drop x;",
          D::err_inactive_root, D::note_active_flag, "x.[active] = false", "b");
    check("eat(x.pair.a); if (b) { x.pair.a = Item(4); } if (i == 0) { i += 1; } "
          "x.pair.a.n;",
          D::err_inactive_root, D::note_moved, "x.pair.a", "b");
    check("label again: entire(x); goto again;", D::err_inactive_root, D::note_moved, "x",
          "goto again;");
    check("while (i < 3) { if (i == 0) { i += 1; } x.pair.read(); "
          "if (b) { eat(x.pair.a); } i += 1; }",
          D::err_partial_object, D::note_moved, "x.pair.a", "b");
    check("while (i < 3) { let mut j: usize = 0; while (j < 2) { j += 1; } "
          "x.pair.read(); if (b) { eat(x.pair.a); } i += 1; }",
          D::err_partial_object, D::note_moved, "x.pair.a", "b");
    check("label retry: let q: bool = b && i < 3; x.pair.read(); "
          "if (q) { eat(x.pair.a); goto retry; }",
          D::err_partial_object, D::note_moved, "x.pair.a", "q");
    // Rebuilding the parent discards the old cause for its children.
    check("eat(x.pair.a); x.pair = Pair(Item(1),Item(2)); drop x.pair.a; x.pair.read();",
          D::err_partial_object, D::note_ended, "drop x.pair.a;");
}

TEST(lifetime_conditional_cleanup) {
    Fixture(function("if (b) { drop_at(&x.pair.a); x.pair.a.[active] = false; }")).valid();
    // b is first in reverse cleanup order. There is no intervening
    // destructor that could restore it through an address saved by drop.
    Fixture(function("if (b) { x.pair.b.[active] = false; } else { drop_at(&x.pair.b); }"))
        .expect(D::err_empty_slot);
    Fixture(function("if (b) { x.pair.a.[active] = false; } else { drop_at(&x.pair.a); }")).valid();
    Fixture(function("if (b) { drop_at(&x.pair.a); }")).valid();
    Fixture(function("drop_at(&x.pair.a); if (true) { x.pair.a.[active] = false; }")).valid();
    Fixture(function("drop_at(&x.pair.a); if (false) { repair(&x.pair.a); }"))
        .expect(D::err_empty_slot);
    Fixture(function("drop_at(&x.pair.a); x.pair.[active] = true;")).expect(D::err_empty_slot);
    Fixture(function("if (b) { consume(x.pair); } else { drop_at(&x.pair.a); }"))
        .expect(D::err_empty_slot);
    Fixture(function("if (b) { consume(x.pair); } else { eat(x.pair.a); }")).valid();
}

TEST(lifetime_pointer_repair) {
    Fixture(function("let t: Item = p->a; p->read();")).expect(D::err_empty_slot);
    Fixture(function("let t: Item = p->a; repair(&p->a); p->read();")).valid();
    Fixture(function("saved = &p->a; restore(p->a); p->read();")).valid();
    Fixture(function("let t: Item = p->a; p->b.n;")).valid();
    Fixture(function("let slot: mut Item* = &x.pair.a; eat(x.pair.a); slot->n;"))
        .expect(D::err_empty_slot);
    Fixture(function("let mut q: mut Item* = &p->a; let slot: mut Item* = q; "
                     "drop_at(slot); q = &p->b; drop_at(slot);"))
        .expect(D::err_empty_slot);
    Fixture(function("let mut q: mut Item* = &p->a; drop_at(q); q = &p->b; q->n;")).valid();
    Fixture(function("*p = Pair(Item(1), Item(p->a.n));")).valid();
    Fixture(function("*p = Pair(Item(1), Item(p->b.n));")).expect(D::err_empty_slot);
    Fixture(function("init_at(p, Pair(Item(1),Item(p->a.n)));")).valid();
    Fixture(function("init_at(p, Pair(Item(1),Item(p->b.n)));")).expect(D::err_empty_slot);
}

TEST(lifetime_element_identity) {
    auto array = [](std::string body) {
        return types + "fn f(mut xs: Item[3], mut i: usize, j: usize) -> void {" + body + "}";
    };
    Fixture(array("eat(xs[i]);")).expect(D::err_empty_slot);
    Fixture(array("eat(xs[i]); i += 1;")).expect(D::err_empty_slot);
    Fixture(array("eat(xs[i]); init_at(&xs[i], Item(7));")).valid();
    Fixture(array("drop_at(&xs[i]); init_at(&xs[j], Item(1));")).valid();
    Fixture(array("drop_at(&xs[0]); init_at(&xs[1], Item(2));")).expect(D::err_empty_slot);
    Fixture(array("let first: mut Item* = &xs[0]; eat(xs[1]); init_at(first + 1,Item(3));"))
        .valid();
    Fixture(array("let first: mut Item* = &xs[0]; eat(xs[1]); init_at(&first[1],Item(3));"))
        .valid();
    Fixture(array("let first: mut Item* = &xs[0]; eat(xs[1]); first[1].n; xs.[active] = false;"))
        .expect(D::err_empty_slot);
    Fixture(array("drop_at(&xs[2]); init_at(&xs[1] + i, Item(4)); xs[2].n;")).valid();
    // Every spelling of the same constant offset selects the same slot.
    for (std::string back : {"one - 1", "one + -1", "one + -1i8", "&one[-1i8]", "&one[-1i64]",
                             "&one[1 - 2]", "(one + 1) + -2"}) {
        const std::string start = "let one: mut Item* = &xs[1]; drop_at(&xs[0]);";
        Fixture(array(start + "init_at(" + back + ", Item(4)); xs[0].n;")).valid();
        // Cancel array cleanup so only the second explicit drop can fail.
        Fixture(array(start + "drop_at(" + back + "); xs.[active] = false;"))
            .expect(D::err_empty_slot);
    }
    Fixture(types + "fn f(p: mut Item*) -> void { drop_at(p); init_at((p + 1) + -1, Item(4));"
                    "p->n; }")
        .valid();
    Fixture(types + "fn f(p: mut Item*) -> void { drop_at(&p[-1]); p[-1i8].n; }")
        .expect(D::err_empty_slot);
    for (auto other : {"p - 0", "(p + 1) - 1", "(p - 1) + 1", "p + (1i8 - 1i8)"})
        Fixture(types + "fn f(p: mut Item*) -> void {drop_at(p); drop_at(" + other + ");}")
            .expect(D::err_empty_slot);
    Fixture(types + "fn f(p: mut Item*) -> void {drop_at(p - as<i8>(-128)); p[128].n;}")
        .expect(D::err_empty_slot);
    Fixture(types + "fn f(p: mut Item*, i: usize) -> void {drop_at(p - i); drop_at(p - i);}")
        .expect(D::err_empty_slot);
    Fixture(types + "fn f(p: mut Item*, i: usize) -> void {drop_at(p - i); drop_at(p + i);}")
        .valid();
    // With an unknown index the finished first element may be the one read.
    Fixture("fn f(mut xs: i32[2], i: usize) -> void { init_at(&xs, [7, xs[i]]); }").valid();
    Fixture("fn f(mut xs: i32[2]) -> void { init_at(&xs, [7, xs[1]]); }").expect(D::err_empty_slot);
    Fixture(array("let last: mut Item* = &xs[2]; let prior: mut Item* = last - 1;"
                  "eat(xs[1]); init_at(prior, Item(3));"))
        .valid();
}

// The same place leads to another slot after its index or pointer changed.
TEST(lifetime_changed_addresses) {
    auto walk = [](std::string body) {
        return types + R"(
struct Node { let next: mut Node*; let slot: usize; let mut item: Item; }
let mut at: usize;
fn step() -> void { at += 1; }
fn bump(i: mut usize*) -> i32 { *i += 1; return 0; }
impl Item { fn add(&self, n: i32, x: i32) -> void {} }
fn f(xs: mut Item*, mut n: mut Node*, mut i: usize, more: bool) -> void {)" +
               body + "}";
    };
    for (auto body : {
             "drop_at(&xs[at]); step(); drop_at(&xs[at]);",
             "let p: mut Item* = &xs[at]; step(); eat(xs[at]); drop_at(p);",
             "drop_at(&n->item); n = n->next; drop_at(&n->item);",
             "drop_at(&n->item); n += 1; drop_at(&n->item);",
             "drop_at(&xs[n->slot]); n = n->next; drop_at(&xs[n->slot]);",
             // The destructor can replace all of *n.
             "drop_at(&xs[n->slot]); drop_at(&xs[n->slot]);",
             "while (more) { drop_at(&xs[i]); i += 1; }",
             "drop_at(&xs[i]); if (more) { i += 1; } drop_at(&xs[i]);",
             "let t: Item = xs[i]; xs[i + 1].add(bump(&i), xs[i].n);",
         })
        Fixture(walk(body)).valid();
    for (auto body : {
             "drop_at(&n->item); n->item.n;",
             "drop_at(&n->item); let last: mut Node* = n; n = n->next; drop_at(&last->item);",
             "drop_at(&xs[i]); let j: usize = i; i += 1; xs[j].n;",
             "let t: Item = xs[n->slot]; xs[n->slot].n;",
             "while (i > 0) { i -= 1; } let t: Item = xs[n->slot]; xs[n->slot].n;",
             "while (more) { drop_at(&xs[i]); xs[i].n; i += 1; }",
         })
        Fixture(walk(body)).expect(D::err_empty_slot);
}

TEST(lifetime_known_slot_values) {
    const auto indexed = [](std::string body) {
        return types +
               "fn f(mut xs:Item[4], b:bool)->void {let mut i:usize=2;"
               "let mut q:mut Item* = &xs[i]; let saved_slot:mut Item* = q;" +
               body + "xs.[active]=false;}";
    };
    Fixture(indexed("drop_at(q); xs[2].n;")).expect(D::err_empty_slot);
    Fixture(indexed("i=1; drop_at(&xs[1]); xs[i].n;")).expect(D::err_empty_slot);
    Fixture(indexed("drop_at(q); i=1; xs[i].n;")).valid();
    Fixture(indexed("drop_at(q); if(b){i=1;} xs[i].n;")).valid();
    Fixture(indexed("drop_at(q); if(b){i=2;} xs[i].n;")).expect(D::err_empty_slot);
    Fixture(indexed("drop_at(q); if(b){q=&xs[2];} q->n;")).expect(D::err_empty_slot);
    Fixture(indexed("drop_at(q); if(b){q=&xs[3];} q->n;")).valid();
    Fixture(indexed("drop_at(q); if(b){i=2;}else{i=2;} xs[i].n;")).expect(D::err_empty_slot);
    Fixture(indexed("drop_at(q); if(b){i=2;}else{i=1;} xs[i].n;")).valid();
    Fixture(indexed("drop_at(q); q=&xs[3]; q->n;")).valid();
    Fixture(indexed("drop_at(q); q=&xs[3]; saved_slot->n;")).expect(D::err_empty_slot);
    Fixture(indexed("drop_at(q); q=&xs[3]; init_at(saved_slot,Item(1)); xs[2].n;")).valid();
}

TEST(lifetime_rebuilding_arrays) {
    const auto array = [](std::string body) {
        return types + "fn f(mut xs:Item[2])->void{drop_at(&xs);" + body + "}";
    };
    Fixture(array("init_at(&xs[0], Item(1)); init_at(&xs[1], Item(2));")).valid();
    Fixture(array("init_at(&xs[0], Item(1));")).expect(D::err_empty_slot);
    Fixture(array("for(let mut i:usize=0;i<2;i+=1){xs[i].n=2;}")).expect(D::err_empty_slot);
    Fixture(types + "fn f(mut xs:Item[2], b:bool)->void{drop_at(&xs);"
                    "if(b){init_at(&xs[0],Item(1));}else{init_at(&xs[1],Item(2));}}")
        .expect(D::err_empty_slot);
    // The inner join lacks a whole array on either path. The outer
    // alternative restores everything, so the proof stops there.
    Fixture(types + "fn f(mut xs:Item[2], a:bool, b:bool)->void{drop_at(&xs);"
                    "if(a){if(b){init_at(&xs[0],Item(1));}else{init_at(&xs[1],Item(2));}}"
                    "else{init_at(&xs[0],Item(1));init_at(&xs[1],Item(2));}}")
        .valid();
    Fixture(array("init_at(&xs[1], Item(1)); xs[0].n; xs.[active]=false;"))
        .expect(D::err_empty_slot);
    Fixture(array("for(let mut i:usize=0;i<2;i+=1){init_at(&xs[i], Item(1));}")).valid();
    Fixture(types + R"(
fn grid(mut xs:Item[2][2])->void {
    drop_at(&xs);
    for(let mut i:usize=0;i<2;i+=1) {
        for(let mut j:usize=0;j<2;j+=1){init_at(&xs[i][j],Item(5));}
    }
})")
        .valid();
    // A collection of field stores never constructs the enclosing HUC record.
    Fixture(function("drop_at(p); init_at(&p->a,Item(1)); init_at(&p->b,Item(2)); p->read();"))
        .expect(D::err_empty_slot);
}

TEST(lifetime_union_parts) {
    const std::string prefix = R"(
extern "C" { struct C { int a; int b; }; }
union U {let mut code:i32;let mut words:i32[3];let mut pair:c::struct_C;}
fn f(mut u:U, b:bool)->void {u.code=1;
)";
    Fixture(prefix + "let a:i32[3]=u.words;}").expect(D::err_empty_slot);
    Fixture(prefix + "u.words[0]=1; u.words[1]=2; u.words[2]=3; let a:i32[3]=u.words;}").valid();
    Fixture(prefix + "u.words[0]=1; let a:i32[3]=u.words;}").valid();
    Fixture(prefix + "u.words[0]=1; u.words[1];}").expect(D::err_empty_slot);
    Fixture(prefix + "if(b){u.words[0]=1;}else{u.words[1]=1;} u.words[2];}")
        .expect(D::err_empty_slot);
    Fixture(prefix + "if(b){u.words[0]=1;}else{u.words[1]=1;} u.words[0];}").valid();
    Fixture(prefix + "u.pair.a=1; u.pair.b=2; let all:c::struct_C=u.pair;}").valid();
    Fixture(prefix + "u.pair.a=1; let all:c::struct_C=u.pair;}").valid();
    Fixture(prefix + "u.pair.a=1; u.pair.b;}").expect(D::err_empty_slot);
    Fixture(prefix + "u.pair.a=1; u.pair.b=2; u.code=7; u.pair.a;}").expect(D::err_empty_slot);
}

TEST(lifetime_array_copy) {
    auto copies = [](std::string body) {
        return "struct Item { let mut n: i32; fn copy(&self) -> Item { return Item(self.n); }"
               "fn drop(&mut self) -> void {} fn [fieldwise] init(&mut self, n: i32); }"
               "fn f(mut xs: Item[2]) -> void { let t: Item = xs[1];" +
               body + "}";
    };
    Fixture(copies("let ys: Item[2] = copy xs; xs.[active] = false;")).expect(D::err_empty_slot);
    Fixture(copies("init_at(&xs[1], Item(3)); let ys: Item[2] = copy xs;")).valid();
}

// A cast pointer to the slot, or into the object around it, can refill it.
TEST(lifetime_cast_repair) {
    Fixture(function("let raw: mut u8* = ptr_as<mut u8*>(&x.pair); drop_at(&x.pair.b);"
                     "init_at(ptr_as<mut Item*>(raw + offset_of<Pair>(.b)), Item(3));"))
        .valid();
    Fixture(function("drop_at(&x.pair.b); init_at(ptr_as<mut Item*>(&x.pair.b), Item(3));"))
        .valid();
    Fixture(function("drop_at(&x.pair.b); init_at(ptr_as<mut i32*>(&x.pair.a), 3);"))
        .expect(D::err_empty_slot);
    Fixture(function("let place: usize = ptr_as<usize>(&x.pair.a) + 0usize; drop_at(&x.pair.a);"
                     "init_at(ptr_as<mut Item*>(place), Item(2)); x.pair.a.n;"))
        .valid();
    Fixture(function("let all: usize = ptr_as<usize>(p); drop_at(p);"
                     "init_at(ptr_as<mut Pair*>(all), Pair(Item(1), Item(2))); p->read();"))
        .valid();
    Fixture(function("let slot: mut Item* = &x.pair.a; let again: (mut Item*)* = &slot;"
                     "drop_at(slot); init_at(*again, Item(2)); x.pair.a.n;"))
        .valid();
    // A cast leads from a part back to the object around it.
    const std::string part = "let part: mut Item* = &p->a; drop_at(p);";
    const std::string rebuild = "init_at(ptr_as<mut Pair*>(part), Pair(Item(1), Item(2)));";
    Fixture(function(part + "p->read();")).expect(D::err_empty_slot);
    Fixture(function(part + "part->n;")).expect(D::err_empty_slot);
    Fixture(function(part + rebuild + "p->read();")).valid();
    Fixture(types + "struct Whole { let mut pair: Pair; let mut other: Item; }"
                    "fn f(p: mut Whole*) -> void { let part: mut Item* = &p->pair.a;"
                    "drop_at(&p->pair); ptr_as<mut Whole*>(part)->other.n; }")
        .valid();
    Fixture(types + "fn f(mut xs: Item[2]) -> void { let first: mut Item* = &xs[0]; drop_at(&xs);"
                    "init_at(ptr_as<mut Item[2]*>(first), [Item(3), Item(4)]); xs[1].n; }")
        .valid();
    Fixture(types + "fn f(p: mut Item*, place: usize) -> void { drop_at(p);"
                    "init_at(ptr_as<mut Item*>(place), Item(2)); drop_at(p); }")
        .valid();
    Fixture(types + "fn f() -> void { let [align(8)] mut bytes: u8[16];"
                    "let slots: mut Item* = ptr_as<mut Item*>(&bytes[0]);"
                    "let second: mut Item* = ptr_as<mut Item*>(&bytes[size_of<Item>()]);"
                    "init_at(second, Item(1)); drop_at(&slots[1]); init_at(second, Item(2));"
                    "drop_at(&slots[1]); }")
        .valid();
    Fixture(types + "struct [base] Base { fn [fieldwise] init(&mut self); }"
                    "struct Child : Base { let mut x: Item; fn init(&mut self) : x = Item(1) {} }"
                    "fn f(mut c: Child) -> void { let base: mut Base* = &c; drop_at(&c.x);"
                    "init_at(&ptr_as<mut Child*>(base)->x, Item(2)); }")
        .valid();
}

// An address of self can leave an initializer. A relocatable result or
// parameter has moved since then, so such an address is stale.
TEST(lifetime_saved_self) {
    auto boxes = [](std::string attribute, std::string init, std::string body) {
        return types +
               "fn later() -> void { init_at(saved, Item(9)); }"
               "fn save(p: mut Item*) -> i32 { saved = p; return 0; }"
               "struct " +
               attribute + " Box { let mut x: Item; " + init +
               "} fn make() -> Box { return Box(Item(1)); }"
               "fn f(mut given: Box) -> void {" +
               body + "}";
    };
    const std::string plain = "fn [fieldwise] init(&mut self, x: Item);";
    const std::string field = "let y: i32 = save(&self.x);" + plain;
    // Move through a pointer to leave cleanup due without running a
    // destructor. Only the initializer can have published the address.
    const std::string probe = "let t: Item = *(&box.x); later(); box.x.n;";
    const std::string local = "let mut box: Box = Box(Item(1));" + probe;
    const std::string result = "let mut box: Box = make();" + probe;
    const std::string parameter = "let t: Item = *(&given.x); later(); given.x.n;";
    Fixture(boxes("", plain, local)).expect(D::err_empty_slot);
    Fixture(boxes("", field, local)).valid();
    for (auto &body : {result, parameter}) {
        Fixture(boxes("", field, body)).expect(D::err_empty_slot);
        Fixture(boxes("[norelocate]", field, body)).valid();
    }
}

TEST(lifetime_saved_pointer_field) {
    const std::string n = types + "struct Node {let item:mut Item*;}"
                                  "fn f(node:mut Node*)->void {";
    // The destructor can replace *node, but cannot retarget a fixed copy.
    Fixture(n + "drop_at(node->item); drop_at(node->item);}").valid();
    Fixture(n + "let saved:mut Item* = node->item; drop_at(saved); drop_at(saved);}")
        .expect(D::err_empty_slot);
    Fixture("struct [nocopy] Token {let key:i32;} struct Node {let item:mut Token*;}"
            "fn f(node:mut Node*)->void {drop_at(node->item); drop_at(node->item);}")
        .expect(D::err_empty_slot);
}

TEST(lifetime_destructor_escape) {
    Fixture(function("drop_at(&x.pair.a); drop_at(&x.pair.a);")).expect(D::err_empty_slot);
    Fixture(function("drop_at(&x.pair.a); init_at(saved, Item(8)); x.pair.a.n;")).valid();
    Fixture(function("drop_at(&x.pair); restore(Item(4)); x.pair.read();")).valid();
    Fixture(function("drop_at(&x.pair.a); if (false) { restore(Item(3)); } x.pair.a.n;"))
        .expect(D::err_empty_slot);
    // This type requires cleanup state but executes no destructor code.
    Fixture("struct [nocopy] Token { let key: i32; } fn elsewhere() -> void {}"
            "fn f(mut t: Token) -> void { drop_at(&t); elsewhere(); t.key; }")
        .expect(D::err_empty_slot);
}

TEST(lifetime_extracted_union) {
    auto unions = [](std::string body) {
        return types +
               "union Slot { let mut item: Item; let mut code: i32; }"
               "fn f(p: mut Slot*) -> i32 {" +
               body + "}";
    };
    Fixture(unions("let t: Item = p->item; return p->code;")).expect(D::err_empty_slot);
    Fixture(unions("let t: Item = p->item; p->code = 1; return p->code;")).valid();
    Fixture(unions("init_at(&p->item, Item(2)); return p->code;")).expect(D::err_empty_slot);
    const std::string scalar = "union U {let mut a:i32; let mut b:i32;} fn f(mut v:U)->i32 {"
                               "v.a=3; init_at(&v.b, v.a+1);";
    Fixture(scalar + "return v.b;}").valid();
    Fixture(scalar + "return v.a;}").expect(D::err_empty_slot);
}

// The facts of one flag cover one local. Otherwise the cost of a long
// function grows with the cube of its conditional moves.
TEST(lifetime_many_flags) {
    std::string body;
    for (int i = 0; i < 500; ++i) {
        auto name = "v" + std::to_string(i);
        body += "let mut " + name + ": Pair = Pair(Item(1), Item(2)); let q" + name +
                ": mut Item* = &" + name + ".a; if (b) { eat(" + name + ".a); }\n";
    }
    Fixture(function(body)).valid();
}

TEST(lifetime_evidence_paths) {
    Fixture(function("if (b) { drop_at(&p->a); } else { drop_at(p); } p->a.n;"))
        .expect(D::err_empty_slot);
    Fixture(function("if (b) { drop_at(&p->a); } else { drop_at(&p->b); } p->read();"))
        .expect(D::err_empty_slot);
    Fixture(function("if (b) { drop_at(&p->a); } else { drop_at(&p->b); } p->a.n;")).valid();
    Fixture(function("if (b) { drop_at(&p->a); } else { drop_at(p); init_at(&p->a, Item(1)); }"
                     "p->read();"))
        .expect(D::err_empty_slot);
    Fixture(function("if (b) { drop_at(&p->a); } else { drop_at(p); init_at(&p->a, Item(1)); }"
                     "p->b.n;"))
        .valid();
    Fixture(function("drop_at(&p->a); if (b && false) { drop_at(&p->a); }")).valid();
    Fixture(function("drop_at(&p->a); if (b && false) { repair(&p->a); } drop_at(&p->a);"))
        .expect(D::err_empty_slot);
    Fixture(function("drop_at(&p->a); if (i == -1) { drop_at(&p->a); }")).valid();
    Fixture(function("drop_at(&p->a); if (i == -1) { repair(&p->a); } drop_at(&p->a);"))
        .expect(D::err_empty_slot);
    Fixture(types + "struct Address {let p:mut Item*;} "
                    "fn f(mut x:Address)->void {drop_at(x.p);drop_at(x.p);}")
        .expect(D::err_empty_slot);
    Fixture(types + "fn change(i:mut usize*)->void{*i=1;}"
                    "fn f(p:mut Item*,mut i:usize)->void{drop_at(&p[i]);change(&i);p[i].n;}")
        .valid();
    Fixture(types + "fn f(p:mut Item*,mut i:usize)->void{let j:usize=i;drop_at(&p[j]);"
                    "i=0;p[j].n;}")
        .expect(D::err_empty_slot);
    Fixture(types + "fn f(mut a:Item[2])->void {drop_at(&a[0+1]); a[1].n; a.[active]=false;}")
        .expect(D::err_empty_slot);
    // A global has no cleanup state, so only this check covers it.
    auto global = [](std::string body) {
        return types +
               "let [noinit] mut log: Item; let [noinit] mut logs: Item[2];"
               "fn f(i: usize) -> void {" +
               body + "} fn main() -> i32 { return 0; }";
    };
    Fixture(global("let t: Item = log; log = Item(3);")).expect(D::err_empty_slot);
    Fixture(global("let t: Item = log; init_at(&log, Item(3)); log.n;")).valid();
    Fixture(global("let t: Item = logs[i]; logs[i].n;")).expect(D::err_empty_slot);
    Fixture(global("let t: Item = logs[i]; repair(&log); logs[i].n;")).valid();
    Fixture(global("repair(&log); let t: Item = log; let s: Item = logs[i]; drop_at(&logs[0]);"
                   "log.n;"))
        .valid();
    Fixture("struct T {fn [fieldwise] init(&mut self); fn drop(&mut self)->void{}}"
            "struct Holder {let mut items:T[3];}"
            "fn f(mut h:Holder)->void{let p:mut Holder* = &h;let a:T[3]=take p->items;}")
        .valid();
}

TEST(lifetime_manual_boundaries) {
    Fixture(types + "fn f(p: mut i32*) -> void { init_at(p, die(*p)); }").valid();
    Fixture(types + "fn f(p: mut Item*) -> void { init_at(p, die(p->n)); }")
        .expect(D::err_empty_slot);
    Fixture(types + "fn f(p: mut i32*) -> void { *p = die(*p); }").valid();
    Fixture(types + "fn f(mut n: i32) -> void { init_at(&n, (old n) + 1); }").valid();
    Fixture(types + "fn f(mut n: i32) -> i32 { drop n; drop_at(&n); n.[active]=false; return n; }")
        .valid();
    Fixture("fn f() -> i32 { let [noinit] mut x: i32; x.[active] = false; return x; }")
        .expect(D::err_inactive_root);
    Fixture("fn f() -> i32 { let [noinit] mut x: i32; x=1; drop x; return x; }").valid();
}

TEST(lifetime_wrapped_index) {
    // Three is invertible modulo 2^64. This index is zero for
    // i = 0x5555555555555555, so a repair of *p is possible.
    Fixture(types + R"(
fn f(p: mut Item*, i: usize) -> i32 {
    let k: usize = i + i + i + 1;
    if (k != 0) { return 0; }
    drop_at(p);
    init_at(&p[k], Item(7));
    return p->n;
})")
        .valid();
    // In contrast, an odd index is always different from zero.
    Fixture(types + "fn f(p:mut Item*, i:usize)->i32 {drop_at(p);"
                    "init_at(&p[i+i+1],Item(7)); return p->n;}")
        .expect(D::err_empty_slot);
    // The inclusive end of this indexed slot lies at the signed boundary.
    Fixture(types + "fn f(p:mut Item*, i:usize)->i32 {let k:usize=i+0x1fff_ffff_ffff_ffffusize;"
                    "if(k!=0){return 0;} drop_at(&p[k]); init_at(&p[k],Item(7)); return p->n;}")
        .valid();
}

const std::string rows = R"(
struct [nocopy] Cell {
    let mut n: i32;
    fn [fieldwise] init(&mut self, n: i32);
}
struct Row {
    let mut a: Cell;
    let mut b: Cell;
    let mut n: i32;
    fn [fieldwise] init(&mut self, a: Cell, b: Cell, n: i32);
}
struct Grid { let mut rows: Row[2]; let mut last: Cell; }
)";

TEST(lifetime_equal_addresses_at_join) {
    // Both members have the same address. Neither member is selected on
    // every incoming edge. The order of the arms cannot decide the result.
    for (auto choice : {"first ? &u.a : &u.b", "!first ? &u.b : &u.a"})
        Fixture(rows +
                "union U {let mut a:Cell; let mut b:Cell;}"
                "fn f(first:bool)->i32 {let mut u:U; let q:mut Cell* = " +
                choice + "; init_at(q,Cell(7)); return first ? u.a.n : u.b.n;}")
            .valid();
    // The integer route to the same number has no typed stride proof.
    // 12*i can wrap to the byte offset of b.
    const std::string typed = "&r[i].a";
    const std::string bits = "ptr_as<mut Cell*>(ptr_as<usize>(r) + t + t + t + t)";
    for (auto choice : {typed + " : " + bits, bits + " : " + typed})
        Fixture(rows +
                "fn f(r:mut Row*,i:usize,c:bool)->i32 {let t:usize=i+i+i;"
                "let q:mut Cell* = c ? " +
                choice + "; drop_at(&r->b); init_at(q,Cell(7)); return r->b.n;}")
            .valid();
}

TEST(lifetime_loop_origin) {
    // The offset cancels out of the read, but the origin of the typed
    // pointer step can still refer to another place in the previous round.
    Fixture(rows + R"(
fn f(r: mut Row*, mut i: usize) -> i32 {
    let mut again: bool = false;
    drop_at(&r->b);
    for (;;) {
        let t: usize = i + i + i;
        let q: mut Row* = ptr_as<mut Row*>(ptr_as<usize>(r) + t + t + t + t);
        if (again) { return (q - i)->b.n; }
        init_at(&q->a, Cell(7));
        i = 0;
        again = true;
    }
})")
        .valid();
}

TEST(lifetime_distinct_array_fields) {
    auto grid = [](std::string op) {
        return rows +
               "fn f(g:mut Grid[2]*,i:usize,k:usize)->i32 {"
               "drop_at(&(*g)[0].rows[1].a);" +
               op + "return (*g)[0].rows[1].a.n;}";
    };
    Fixture(grid("(*g)[i].rows[k].n=3;")).expect(D::err_empty_slot);
    Fixture(grid("init_at(&(*g)[i].rows[k].a,Cell(3));")).valid();
    auto element = [](std::string op) {
        return rows +
               "fn f(p:mut Row[3]*,i:usize,k:usize)->void {"
               "drop_at(&(*p)[k].a);" +
               op + "drop_at(&(*p)[k]);}";
    };
    Fixture(element("(*p)[i].n=3;")).expect(D::err_empty_slot);
    Fixture(element("init_at(&(*p)[i].a,Cell(3));")).valid();
}

TEST(lifetime_repair_bound) {
    auto item = [](int i) { return "init_at(&(*p)[" + std::to_string(i) + "],Cell(7));"; };
    std::string choices = rows + "fn f(p:mut Cell[12]*,k:usize)->void {drop_at(p);";
    std::string all;
    for (int n = 0; n < 6; ++n) {
        choices += "if ((k & " + std::to_string(1 << n) + "usize)!=0) {" + item(2 * n) +
                   "} else {" + item(2 * n + 1) + "}";
        all += item(2 * n);
    }
    // Even with no common missing index each path lacks six elements.
    Fixture(choices + "drop_at(p);}").expect(D::err_empty_slot);
    // One path can complete all twelve.
    Fixture(choices + all + "drop_at(p);}").valid();
    // A single unknown construction completes at most one record.
    Fixture(rows + "fn f(p:mut Cell[3]*,i:usize)->void {drop_at(p);"
                   "init_at(&(*p)[i],Cell(7)); drop_at(p);}")
        .expect(D::err_empty_slot);
}

TEST(lifetime_activation_in_block) {
    const auto build = rows + "fn f(p:mut Row*)->void {init_at(p,Row(Cell(1),Cell(2),3));";
    Fixture(build + "drop_at(p);}").valid();
    Fixture(build + "drop_at(&p->a); drop_at(p);}").expect(D::err_empty_slot);
    Fixture(build + "drop_at(p); drop_at(p);}").expect(D::err_empty_slot);
    Fixture(build + "drop_at(&p->b); init_at(&p->b,Cell(4)); drop_at(p);}").valid();
}

TEST(lifetime_reaching_activation) {
    const auto prefix = rows + "fn f(p:mut Cell*,b:bool)->void {drop_at(p);";
    // A successful construction on a path that returns cannot help the drop.
    Fixture(prefix + "if(b){init_at(p,Cell(2)); return;} drop_at(p);}").expect(D::err_empty_slot);
    Fixture(prefix + "if(b){init_at(p,Cell(2));} drop_at(p);}").valid();
    // Only the unbuilt path has cleanup enabled.
    Fixture(rows + "fn f(b:bool)->void {let mut x:Cell=Cell(1); let p:mut Cell* = &x;"
                   "drop_at(p); if(b){init_at(p,Cell(2)); x.[active]=false;}}")
        .expect(D::err_empty_slot);
}

TEST(lifetime_possible_field_repairs) {
    std::string body = rows + "fn f(r:mut Row*,k:usize)->void {drop_at(&r->a);";
    for (unsigned n = 0; n < 6; ++n)
        body += "if ((k & " + std::to_string(1u << n) + "usize)!=0) {r->n=1;}else{r->n=2;}";
    Fixture(body + "drop_at(r);}").expect(D::err_empty_slot);
    Fixture(body + "if (k==0) { init_at(&r->a,Cell(1)); } drop_at(r);}").valid();
}

TEST(lifetime_saved_index_in_loop) {
    Fixture(rows + R"(
fn f(p: mut Cell*, mut i: usize, mut n: i32) -> void {
    while (n > 0) {
        n -= 1;
        drop_at(&p[i]);
        i += 1;
        p[i].n;
    }
})")
        .valid();
    Fixture(rows + "fn f(p:mut Cell*,mut i:usize)->void {let q:mut Cell* = &p[i+1];"
                   "drop_at(q); i+=1; p[i].n;}")
        .expect(D::err_empty_slot);
}

TEST(lifetime_immutable_loop_index) {
    Fixture(types + R"(
fn refill(xs: mut Item[2]*) -> void {
    drop_at(xs);
    for (let mut i: usize = 0; i < 2; i += 1) {
        let k: usize = i;
        let at: usize* = &k;
        init_at(&(*xs)[*at], Item(7));
    }
    drop_at(xs);
})")
        .valid();
}

TEST(lifetime_cancelled_array_index) {
    // At the read, i is zero. During the earlier drop it was one.
    // The element address is independent of i, but the enclosing array
    // still depends on it.
    Fixture(rows + R"(
struct Duo {
    let mut x: Cell[2];
    fn [fieldwise] init(&mut self, x: Cell[2]);
}
fn f(all: mut Duo[2]*, k: usize) -> i32 {
    let mut i: usize = 1;
    drop_at(all);
    for (;;) {
        if (i == 0) { return (*all)[i].x[k - i - i].n; }
        init_at(&(*all)[0], Duo([Cell(7), Cell(8)]));
        init_at(&(*all)[1], Duo([Cell(9), Cell(10)]));
        drop_at(&(*all)[i].x);
        i = 0;
    }
})")
        .valid();
    Fixture(rows + "fn f(p:mut Cell[4]*,i:usize,k:usize)->i32{"
                   "let q:mut Cell* = &(*p)[k]+i-i; drop_at(p); return q->n;}")
        .expect(D::err_empty_slot);
}
} // namespace

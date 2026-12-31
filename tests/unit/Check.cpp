#include "support/Fixture.h"
#include <tuple>
#include <type_traits>

using namespace huc;
using test::Fixture;

namespace {
void standalone(std::string name) {
    Fixture f(
        AnalysisRequest{.root = std::string(HUC_TEST_ROOT "/docs/huc0/examples/") + name + ".huc0",
                        .require_entry = true});
    f.valid();
    CHECK(f.program.entry);
}
} // namespace
TEST(check_arrays) {
    standalone("arrays");
}
TEST(check_order) {
    standalone("assignment-order");
}
TEST(check_declarations) {
    standalone("declarations-and-impl");
}
TEST(check_inheritance) {
    standalone("inheritance");
}
TEST(check_take) {
    standalone("take-and-extraction");
}
TEST(check_receipt) {
    standalone("receipt");
}
TEST(check_c_history) {
    standalone("c-declaration-order");
}

TEST(check_name_order) {
    Fixture("fn f() -> i32 {return g();} fn g() -> i32 {return 2;}").expect(D::err_unknown_name);
    Fixture("fn f() -> i32;").expect(D::err_missing_definition);
    Fixture(
        "struct Node; fn f(x: Node*) -> usize {return size_of<Node>();} struct Node {let x:i32;}")
        .expect(D::err_incomplete_type);
    Fixture(R"(extern "C" {struct Node;} fn f() -> usize {return size_of<c::struct_Node>();}
               extern "C" {struct Node {int x;};})")
        .expect(D::err_c_incomplete);
}
TEST(check_literals) {
    Fixture("let x:u8=200+100-50; let y:i8=-128; let z:bool=-1 < 1u64;").valid();
    Fixture("let x:u8=200+100;").expect(D::err_literal_range);
    Fixture("let x:u8=8 / 0;").expect(D::err_literal_division);
}
TEST(check_literal_kind) {
    for (std::string number : {"1", "-1", "1 + 2", "(old 1)", "(old 1u8)", "-128i8"}) {
        Fixture integer("let x: f32 = " + number + ";");
        integer.expect(D::err_literal_kind);
        CHECK(integer.diags.all().front().message() == "cannot use this integer literal as 'f32'");
    }

    for (std::string number : {"1.0", "-1.0", "(old 1.0)", "+(old -1.0f32)"}) {
        Fixture floating("let y: i32 = " + number + ";");
        floating.expect(D::err_literal_kind);
        CHECK(floating.diags.all().front().message() ==
              "cannot use this floating literal as 'i32'");
    }
    Fixture("fn f(v:f32)->i32{return -(old v);}").expect(D::err_type_mismatch);
}
TEST(check_guarded_old) {
    Fixture("fn f(p:i32*) -> bool { return false && (old *p != 0); }").expect(D::err_guarded_old);
    Fixture("fn f(p:i32*) -> bool { return (old p != null && *p != 0); }").valid();
}
TEST(check_module_visibility) {
    Fixture f(AnalysisRequest{
        .root = "app.huc0",
        .overlays = {{"app.huc0", "module app; import lib; fn f() -> i32 {return lib::secret();}"},
                     {"lib.huc0", "module lib; fn secret() -> i32 {return 1;}"}}});
    f.expect(D::err_private_name);
}
TEST(check_attributes) {
    Fixture("struct [base, virtual] T {}").expect(D::err_attribute_conflict);
    Fixture("struct [align(3)] T {}").expect(D::err_attribute_argument);
    Fixture("struct T { let a:i32; fn [fieldwise] init(&mut self); }")
        .expect(D::err_field_initializer);
    Fixture("struct T { let [bits(3)] mut a:i32; } fn p(t:T*) -> i32* {return &t->a;}")
        .expect(D::err_bit_field_address);
}
TEST(check_function_values) {
    Fixture(
        "type F=fn(i32)->i32; fn f(x:i32)->i32{return x+1;} fn g()->i32{let cb:F=f;return cb(41);}")
        .valid();
    Fixture("fn f()->void{} let cb:fn()->i32=f;").expect(D::err_function_signature);
}

namespace {
std::string owner(std::string body) {
    return R"(
struct [nocopy] Handle {
    fn [fieldwise] init(&mut self);
    fn borrow(&self, mut other: Handle) -> void {}
}
fn consume(h: Handle) -> void {}
fn pair(p: Handle*, h: Handle) -> void {}
fn work(c: bool) -> void {
    let mut x: Handle = Handle();
)" + body + "\n}";
}
} // namespace
TEST(check_owner_flow) {
    Fixture(owner("consume(x); consume(x);")).expect(D::err_inactive_root);
    Fixture(owner("if (c) { consume(x); } consume(x);")).expect(D::err_inactive_root);
    Fixture(owner("while (c) { consume(x); }")).expect(D::err_inactive_root);
    Fixture(owner("while (c) { consume(x); x = Handle(); }")).valid();
    Fixture(owner("x = x;")).expect(D::err_inactive_root);
    Fixture(owner("x = (old x);")).valid();
}
TEST(check_argument_order) {
    Fixture(owner("x.borrow(x);")).expect(D::err_receiver_moved);
    Fixture(owner("pair(&x, x);")).expect(D::err_argument_address);
    Fixture(owner("pair((old &x), x);")).expect(D::err_argument_address);
}
TEST(check_fixed_once) {
    Fixture(owner("let [noinit] n: i32; if(c){n=1;} else{n=2;} let y: i32=n;")).valid();
    Fixture(owner("let [noinit] n: i32; if(c){n=1;} n=2;")).expect(D::err_fixed_reinit);
    Fixture(owner("let [noinit] n: i32; if(c){n=1;} let y: i32=n;")).expect(D::err_inactive_root);
}
TEST(check_cleanup_flags) {
    Fixture conditional(owner("if (c) { consume(x); }"));
    conditional.valid();
    auto dump = conditional.ir.dump(conditional.program);
    CHECK(dump.find("guarded_drop") != std::string::npos);
    CHECK(dump.find("drop_if_active") == std::string::npos);
    Fixture direct(owner("consume(x);"));
    direct.valid();
    CHECK(direct.ir.dump(direct.program).find("active_flag") == std::string::npos);
}

TEST(virtual_name_overload) {
    std::string defs = R"(
struct [virtual] Shape {
    fn [abstract] area(&self) -> i32;
    fn [virtual] width(&self) -> i32 { return 12; }
}
type Reader = fn(Shape*) -> i32;
type Slot = fn [virtual] (Shape*) -> i32;
struct Visitor {
    fn init(&mut self, reader: Reader) {}
    fn init(&mut self, slot: Slot) {}
}
)";
    Fixture(defs + "let g:Visitor=Visitor(Shape::width); fn main()->i32{return 0;}")
        .expect(D::err_ambiguous_call);
    Fixture(defs + "let g:Visitor=Visitor(Shape::area); fn main()->i32{return 0;}").valid();
    Fixture(defs + "let g:Visitor=Visitor(as<Reader>(Shape::width)); fn main()->i32{return 0;}")
        .valid();
    Fixture(defs + "let g:Reader=Shape::area;").expect(D::err_abstract_call);
    Fixture(defs + "let g:Slot=as<Slot>(Shape::area);").valid();
    Fixture(defs + "let g:Reader=ptr_as<Reader>(Shape::area);").expect(D::err_abstract_call);
    Fixture(defs + "let a:Slot=Shape::width; let g:Reader=ptr_as<Reader>(a);")
        .expect(D::err_pointer_cast);
}

// Rank every pair of pointer parameters over three levels, alone and beside
// a number. The host compiler's overload resolution supplies the answers.
namespace {
struct Window {};
struct Dial : Window {};
struct Deep : Dial {};
using Pointers = std::tuple<const Deep *, Deep *, const Dial *, Dial *, const Window *, Window *>;
const std::string spelled[] = {"Deep*",     "mut Deep*", "Dial*",
                               "mut Dial*", "Window*",   "mut Window*"};
const std::string levels = "struct [base] Window{} struct [base] Dial:Window{} struct Deep:Dial{} ";

template <class A, class M, class B, class N> struct Pick {
    int which;
    Pick(A, M) : which(1) {}
    Pick(B, N) : which(2) {}
};
template <size_t Case> void compare_choice() {
    constexpr size_t from = Case % 2, a = Case / 2 % 6, b = Case / 12 % 6, second = Case / 72;
    if constexpr (a != b || second) {
        using P = std::tuple_element_t<from, Pointers>;
        using A = std::tuple_element_t<a, Pointers>;
        using B = std::tuple_element_t<b, Pointers>;
        using Host = Pick<A, std::conditional_t<second == 1, long, int>, B,
                          std::conditional_t<second == 2, long, int>>;
        auto init = [&](size_t pointer, bool wide) {
            std::string number = !second ? "" : wide ? ",n:i64" : ",n:i32";
            return "fn init(&mut self,p:" + spelled[pointer] + number + "){} ";
        };
        Fixture f(levels + "struct Pick{" + init(a, second == 1) + init(b, second == 2) +
                  "} fn f(p:" + spelled[from] + ")->Pick{return Pick(p" + (second ? ",1i32" : "") +
                  ");}");
        if constexpr (std::is_constructible_v<Host, P, int>) {
            f.valid();
            for (auto &e : f.program.exprs)
                if (e.op == front::Op::Construct)
                    CHECK(e.symbol ==
                          f.program.types[e.type].constructors.at(Host(P{}, 1).which - 1));
        } else
            f.expect(std::is_convertible_v<P, A> || std::is_convertible_v<P, B>
                         ? D::err_ambiguous_call
                         : D::err_no_match);
    }
}
template <size_t... Case> void compare_choices(std::index_sequence<Case...>) {
    (compare_choice<Case>(), ...);
}
} // namespace
TEST(pointer_overloads) {
    compare_choices(std::make_index_sequence<2 * 6 * 6 * 3>());
    // A bare null prefers no pointer. A typed one has the type of a pointer.
    const std::string pick = levels + "struct Pick{fn init(&mut self,p:Dial*){} "
                                      "fn init(&mut self,p:Window*){}} fn f()->Pick{return ";
    Fixture(pick + "Pick(null);}").expect(D::err_ambiguous_call);
    Fixture(pick + "Pick(as<Dial*>(null));}").valid();
}

TEST(check_path_specific_notes) {
    auto src = owner(R"(if (c) {
        consume(x);
        consume(x);
    } else {
        consume(x);
    })");
    Fixture f(src);
    f.expect(D::err_inactive_root);
    auto &failure = f.diags.all().front();
    auto first = failure.notes.front();
    CHECK(first.id == D::note_moved);
    CHECK(first.span.begin < failure.span.begin);
    CHECK(f.sources.text(first.span) == "x");
    Fixture(owner(R"(x.[active] = "true";)")).expect(D::err_active_form);
}

TEST(check_candidate_evidence) {
    Fixture f(R"(
struct S {
    fn init(&mut self, value: u8) {}
    fn init(&mut self, value: u16) {}
}
fn check()->void { S(70000); }
)");
    f.expect(D::err_no_match);
    auto &failure = f.diags.all().front();
    CHECK(failure.notes.size() == 2);
    for (auto &note : failure.notes) {
        CHECK(note.id == D::note_candidate);
        CHECK(note.message().find("'70000' as argument 1") != std::string::npos);
        CHECK(f.sources.text(note.span) == "value");
    }
    Fixture single("fn f(n:u8)->void{} fn g()->void{f(old 300);}");
    single.expect(D::err_literal_range);
    auto &required = single.diags.all().front().notes.at(0);
    CHECK(required.id == D::note_required_type);
    CHECK(single.sources.text(required.span) == "u8");
}

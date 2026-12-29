#include "huc/common/Numbers.h"
#include "huc/huc0/Compiler.h"
#include "support/Fixture.h"
#include "support/Programs.h"
#include <array>

namespace {
using huc::D;
using test::Fixture;

// Generate the Cartesian product of operand types. Compare every relation in
// both orders against an integer that holds the entire range of both operands.
std::string comparisons() {
    std::string source = R"(module numbers;
extern "C" {
    static int order(long x, unsigned long y) {
        __int128 a = x, b = y;
        return (a > b) - (a < b);
    }
}
fn [noinline] check(s: i64, u: u64) -> i32 {
)";
    int i = 0;
    for (std::string left : {"i8", "i16", "i32", "i64", "isize"})
        for (std::string right : {"u8", "u16", "u32", "u64", "usize"}) {
            source += "{let x:" + left + "=as<" + left + ">(s);";
            source += "let y:" + right + "=as<" + right + ">(u);";
            source += "let k:i32=c::order(x,y);\n";
            for (std::string op : {"==", "!=", "<", "<=", ">", ">="}) {
                source += "if ((x " + op + " y) != (k " + op + " 0) || (y " + op + " x) != (0 " +
                          op + " k)) { return " + std::to_string(++i) + "; }\n";
            }
            source += "}\n";
        }
    source += R"(
    return 0;
}
fn main() -> i32 {
    let bits: u64[21] = [
        0, 1, 2, 126, 127, 128, 129, 255, 256, 32767, 32768, 65535,
        0x7fffffff, 0x80000000, 0xffffffff, 0x100000000,
        0x7fffffffffffffff, 0x8000000000000000, 0x8000000000000001,
        0xfffffffffffffffd, 0xffffffffffffffff,
    ];
    for (let mut i: usize = 0; i < 21; i += 1) {
        for (let mut j: usize = 0; j < 21; j += 1) {
            let result: i32 = check(as<i64>(bits[i]), bits[j]);
            if (result != 0) { return result; }
        }
    }
    let mut seed: u64 = 940213;
    for (let mut i: usize = 0; i < 48; i += 1) {
        seed = seed * 6364136223846793005 + 1;
        let s: i64 = as<i64>(seed);
        seed = seed * 6364136223846793005 + 1;
        let result: i32 = check(s, seed);
        if (result != 0) { return result; }
    }
    return 0;
})";
    return source;
}
TEST(mixed_sign_scalar_comparisons) {
    for (auto level : {huc::OptimizationLevel::O0, huc::OptimizationLevel::O2}) {
        test::Program program(level);
        program.source(comparisons());
        program.compile();
        CHECK(program.run().empty());
    }
}

// Arithmetic without a limit, checked against 128-bit host integers.
TEST(exact_integers) {
    using Wide = __int128;
    auto exact = [](Wide v) {
        auto low = [](Wide part) { return huc::Integer::from_bits(uint64_t(part), 64, false); };
        auto high = huc::Integer::from_bits(uint64_t(v >> 64), 64, true);
        return high.shift("<<", 64).apply("|", low(v));
    };
    std::vector<Wide> values;
    for (int bit : {0, 1, 2, 7, 8, 31, 32, 62})
        for (int near : {-1, 0, 1})
            for (int sign : {-1, 1})
                values.push_back(((Wide(1) << bit) + near) * sign);
    for (auto a : values) {
        for (auto b : values) {
            auto same = [&](std::string_view op, Wide expected) {
                CHECK(exact(a).apply(op, exact(b)).compare(exact(expected)) == 0);
            };
            same("+", a + b);
            same("-", a - b);
            same("*", a * b);
            same("&", a & b);
            same("|", a | b);
            same("^", a ^ b);
            if (b) {
                same("/", a / b);
                same("%", a % b);
            }
            CHECK(exact(a).compare(exact(b)) == (a > b) - (a < b));
        }
        for (unsigned count : {0, 1, 5, 63, 64}) {
            CHECK(exact(a).shift("<<", count).compare(exact(a * (Wide(1) << count))) == 0);
            CHECK(exact(a).shift(">>", count).compare(exact(a >> count)) == 0);
        }
        CHECK(exact(a).fits(32, true) == (a == int32_t(a)));
        CHECK(exact(a).fits(32, false) == (a == uint32_t(a)));
        CHECK(exact(a).low_bits() == uint64_t(a));
    }
    // Far outside every type.
    auto far = huc::Integer("1");
    for (int i = 0; i < 10; ++i)
        far = far.shift("<<", huc::Integer::max_shift);
    CHECK(!far.fits(64, false) && far.compare(far.negate()) == 1);
    for (int i = 0; i < 10; ++i)
        far = far.shift(">>", huc::Integer::max_shift);
    CHECK(far.str() == "1" && far.negate().shift(">>", 127).str() == "-1");
}

TEST(number_messages) {
    const std::string inits = "struct Small{fn init(&mut self,n:u8){} fn init(&mut self,n:u16){}} "
                              "struct Flip{fn init(&mut self,n:i8){} fn init(&mut self,n:u8){}} ";
    auto reasons = [&](std::string call, std::string first, std::string second) {
        Fixture f(inits + "fn f()->void{" + call + ";}");
        f.expect(D::err_no_match);
        auto &notes = f.diags.all().front().notes;
        CHECK(notes.size() == 2);
        CHECK(notes[0].message().ends_with(first) && notes[1].message().ends_with(second));
    };
    reasons("Small(1<<16)", "of type 'u8' because its value is 65536",
            "of type 'u16' because its value is 65536");
    reasons("Small(70000)", "'70000' as argument 1 of type 'u8'",
            "'70000' as argument 1 of type 'u16'");
    reasons("Small(old 70000)", "'old 70000' as argument 1 of type 'u8'",
            "'old 70000' as argument 1 of type 'u16'");
    reasons("Flip(1/(~0+1)+(1<<8))", "because a divisor is zero in that type",
            "because its value is 256");
    reasons("Flip(~-1000)", "because its value is 999",
            "because '~' cannot take -1000 in that type");

    for (auto [code, message] : {
             std::pair{"let x:i8=-129i8;", "value -129 does not fit 'i8'"},
             {"let x:i32=1<<31;", "value 2147483648 does not fit 'i32': write 1i32 << 31 to keep "
                                  "only the low 32 bits"},
             {"let x:i32=0xff << 24;", "value 4278190080 does not fit 'i32': write 0xffi32 << 24 "
                                       "to keep only the low 32 bits"},
             {"let x:i32=1<<32;", "value 4294967296 does not fit 'i32'"},
             {"let x:u8=~0<<4;", "value 4080 does not fit 'u8': write ~0u8 << 4 to keep only the "
                                 "low 8 bits"},
             {"let x:i32=~7<<30;", "value -8589934592 does not fit 'i32': write ~7i32 << 30 to "
                                   "keep only the low 32 bits"},
             {"let x:u8=~0<<8;", "value 65280 does not fit 'u8'"},
             {"let x:u8=~(1<<8);", "value 256 does not fit 'u8'"},
             {"let x:u64=1<<64;", "value 18446744073709551616 does not fit 'u64'"},
             {"let x:u8=1u8<<~0;", "shift count -1 is outside 0 through 7, the range for 'u8'"},
             {"let x:i32=1<<(1<<64);", "shift count 18446744073709551616 is outside 0 through 127, "
                                       "the range for integer literals"},
             {"let x:i32=1/(2-2);", "the divisor of '/' is zero"},
             {"fn f(x:i32)->i32{return x%0;}", "the divisor of '%' is zero"},
             {"fn f(mut x:u8)->void{x/=~0-255;}", "the divisor of '/=' is zero"},
         }) {
        Fixture f(code);
        CHECK(f.diags.all().size() == 1 && f.diags.all().front().message() == message);
    }
}

// Only `usize` or `isize` can make two parameter lists the same here and
// different on another target.
TEST(target_alias_note) {
    const std::string head = "type Size=usize; type Same=u64; type Call=fn(isize,u8*)->void; ";
    for (auto [first, second, note, at] : {
             std::array{"usize", "u64", "'usize' is 'u64' on this target", "usize"},
             {"u8, m:i64", "u8, m:isize", "'isize' is 'i64' on this target", "isize"},
             {"Same*", "usize*", "'usize' is 'u64' on this target", "usize"},
             {"Size", "Same", "'usize' is 'u64' on this target", "usize"},
             {"usize[3]*", "u64[0x3]*", "'usize' is 'u64' on this target", "usize"},
             {"Call*", "(fn(i64,u8*)->void)*", "'isize' is 'i64' on this target", "isize"},
             {"usize", "usize", "", ""},
             {"Size", "usize", "", ""},
             {"Same", "u64", "", ""},
         }) {
        Fixture f(head + "struct S{fn init(&mut self,n:" + first +
                  "){} fn init(&mut self,n:" + second + "){}}");
        f.expect(D::err_duplicate_name);
        auto &notes = f.diags.all().front().notes;
        CHECK(notes.size() == (*note ? 2 : 1));
        if (*note) {
            CHECK(notes.back().id == D::note_target_alias && notes.back().message() == note);
            CHECK(f.sources.text(notes.back().span) == at);
        }
    }
}

TEST(target_alias_in_another_namespace) {
    for (auto shadow : {"", "type Size=u32;", "type Size=other::Nested;"}) {
        Fixture f(std::string("module other; type Size=usize; type Nested=Size; module test; ") +
                  shadow +
                  "struct S{fn init(&mut self,n:other::Nested*){}"
                  "fn init(&mut self,n:u64*){}}");
        f.expect(D::err_duplicate_name);
        auto &notes = f.diags.all().front().notes;
        CHECK(notes.size() == 2 && notes.back().id == D::note_target_alias);
        CHECK(f.sources.text(notes.back().span) == "usize");
    }
}

// Only a literal-only divisor is an error, and a float can divide by zero.
TEST(zero_divisors_at_runtime) {
    Fixture("fn f(n:i32,mut x:f64)->void{n/0i32;n%as<i32>(0);n/(~0+2);x/0.0;x/=0.0;}").valid();
}

TEST(wide_literal_with_never) {
    for (auto expr : {"(1 << 64) < die()", "die() < (1 << 64)", "-(1 << 80) == die()"})
        Fixture(std::string("fn die()->never{for(;;){}} fn f()->bool{return ") + expr + ";}")
            .valid();
}

// Each operator and literal has a type for an editor.
TEST(number_types) {
    huc::AnalysisRequest r{.root = "app.huc0"};
    auto &src = r.overlays[r.root];
    src = "module app;fn f(x:u8)->bool{let a:i8=-128i8;let b:u8=x<<(1|2);return x<((255|0)+1);}";
    auto a = huc::huc0_analyze(r);
    test::valid(a);
    auto file = a.sources().find(r.root).value();
    for (auto [text, type] : {std::pair{"-128i8", "i8"},
                              {"128i8", "i8"},
                              {"x<<", "u8"},
                              {"1|2", "i32"},
                              {"2)", "i32"},
                              {"x<(", "u8"},
                              {"<((", "bool"},
                              {"255", "i32"},
                              {"1);", "i32"}})
        if (auto found = a.type_at(file, src.find(text)).value_or("no type"); found != type)
            throw std::runtime_error("the type of " + std::string(text) + " is " + found);
}

TEST(wide_comparison_query) {
    huc::AnalysisRequest r{.root = "app.huc0"};
    auto &src = r.overlays[r.root];
    src = "module app; fn f(x:u64)->bool{return x < (1 << 64);}";
    auto a = huc::huc0_analyze(r);
    test::valid(a);
    auto file = a.sources().find(r.root).value();
    CHECK(a.type_at(file, src.find("< ")) == "bool");
    CHECK(!a.type_at(file, src.find("1 <<")));
    CHECK(!a.type_at(file, src.find("<<")));
    CHECK(a.type_at(file, src.rfind("64)")) == "i32");
}

// A long sum is one number. Its nesting has the limit of every expression.
TEST(long_number) {
    std::string sum = "let x:i32=1";
    for (int i = 1; i < 200; ++i)
        sum += i % 2 ? "+1" : "|0";
    Fixture(sum + ";").valid();
    for (int i = 0; i < 20000; ++i)
        sum += "+1";
    Fixture(sum + ";").expect(D::err_nesting_limit);
}
} // namespace

#include "support/Programs.h"

namespace {
// Generate the Cartesian product of operand types, including isize
// and usize. Compare every relation in both orders against an integer
// which represents the entire mathematical range of both operands.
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
} // namespace

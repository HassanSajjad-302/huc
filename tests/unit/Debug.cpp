#include "support/Programs.h"

using namespace huc;

TEST(debug_metadata) {
    for (auto level : {OptimizationLevel::O0, OptimizationLevel::O2}) {
        test::Program program(level);
        program.request.debug_info = true;
        program.request.root = HUC_TEST_ROOT "/tests/debug/inspect.huc0";
        auto result = program.compile();
        auto ir = test::read(*result.find(ArtifactKind::IR));
        CHECK(ir.find("!DICompileUnit") != ir.npos);
        CHECK(ir.find("!DISubprogram") != ir.npos);
        CHECK(ir.find("!DILocation") != ir.npos);
        CHECK(ir.find("!DICompositeType") != ir.npos);
        test::success(
            driver::execute({HUC_DWARFDUMP, "--verify", program.options.object.string()}));
        CHECK(program.run().empty());
        test::success(
            driver::execute({HUC_DWARFDUMP, "--verify", program.options.output.string()}));
    }
}

#ifdef HUC_GDB
TEST(debug_gdb) {
    test::Program program(OptimizationLevel::O0);
    program.request.debug_info = true;
    program.request.root = HUC_TEST_ROOT "/tests/debug/inspect.huc0";
    program.compile();
    test::success(driver::link(program.options));
    auto debug = driver::execute({"timeout",
                                  "15s",
                                  HUC_GDB,
                                  "--batch",
                                  "-nx",
                                  "-quiet",
                                  "-iex",
                                  "set debuginfod enabled off",
                                  "-ex",
                                  "break inspect.huc0:11",
                                  "-ex",
                                  "run",
                                  "-ex",
                                  "print total",
                                  "-ex",
                                  "print p.x",
                                  "-ex",
                                  "print p.y",
                                  "-ex",
                                  "backtrace",
                                  program.options.output.string()});
    test::success(debug);
    for (auto text : {"$1 = 42", "$2 = 30", "$3 = 12", "at inspect.huc0:11", "at inspect.huc0:16"})
        if (debug.message.find(text) == std::string::npos)
            throw std::runtime_error("missing debugger value " + std::string(text) + "\n" +
                                     debug.message);
}
#endif

#ifdef HUC_GDB
TEST(debug_gdb_hierarchy) {
    test::Program program(OptimizationLevel::O0);
    program.request.debug_info = true;
    program.request.root = HUC_TEST_ROOT "/tests/debug/hierarchy.huc0";
    program.compile();
    test::success(driver::link(program.options));
    test::success(driver::execute({HUC_DWARFDUMP, "--verify", program.options.output.string()}));
    auto debug = driver::execute({"timeout",
                                  "15s",
                                  HUC_GDB,
                                  "--batch",
                                  "-nx",
                                  "-quiet",
                                  "-iex",
                                  "set debuginfod enabled off",
                                  "-ex",
                                  "break hierarchy.huc0:20",
                                  "-ex",
                                  "run",
                                  "-ex",
                                  "print sum",
                                  "-ex",
                                  "print node->id",
                                  "-ex",
                                  "print node->next->id",
                                  "-ex",
                                  "print node->weights[1]",
                                  "-ex",
                                  "print node->count",
                                  program.options.output.string()});
    test::success(debug);
    for (auto text : {"$1 = 42", "$2 = 17", "$3 = 29", "$4 = 13", "$5 = -3"})
        if (debug.message.find(text) == std::string::npos)
            throw std::runtime_error("missing debugger value " + std::string(text) + "\n" +
                                     debug.message);
}
#endif

TEST(debug_union_enum_metadata) {
    for (auto level : {OptimizationLevel::O0, OptimizationLevel::O2}) {
        test::Program p(level);
        p.request.debug_info = true;
        p.request.root = HUC_TEST_ROOT "/tests/debug/choices.huc0";
        auto output = p.compile();
        test::success(driver::execute({HUC_DWARFDUMP, "--verify", p.options.object.string()}));
        auto text = test::read(*output.find(ArtifactKind::IR));
        CHECK(text.find("DW_TAG_union_type") != text.npos);
        CHECK(text.find("DW_TAG_enumeration_type") != text.npos);
        CHECK(text.find("DIEnumerator(name: \"low\", value: -1") != text.npos);
        CHECK(text.find("DIEnumerator(name: \"alias\", value: 1") != text.npos);
        CHECK(p.run().empty());
    }
}

#ifdef HUC_GDB
TEST(debug_gdb_switch_arm) {
    test::Program p(OptimizationLevel::O0);
    p.request.debug_info = true;
    p.request.root = HUC_TEST_ROOT "/tests/debug/choices.huc0";
    p.compile();
    test::success(driver::link(p.options));
    auto r = driver::execute({"timeout", "15s", HUC_GDB, "--batch", "-nx", "-quiet", "-iex",
                              "set debuginfod enabled off", "-ex", "break choices.huc0:12", "-ex",
                              "run", "-ex", "print k", "-ex", "print cell->integer", "-ex",
                              "print v", p.options.output.string()});
    test::success(r);
    for (auto text : {"low", "$2 = 42", "$3 = 42"})
        if (r.message.find(text) == std::string::npos)
            throw std::runtime_error(r.message);
}
#endif

#ifdef HUC_GDB
TEST(debug_gdb_repeated_statement) {
    // The statements have identical text and distinct source locations.
    // A breakpoint on the second one must see the first one's effect.
    test::Program p(OptimizationLevel::O0);
    p.request.debug_info = true;
    p.request.root = HUC_TEST_ROOT "/tests/debug/repeated.huc0";
    p.compile();
    test::success(driver::link(p.options));
    auto result = driver::execute({"timeout", "15s", HUC_GDB, "--batch", "-nx", "-quiet", "-iex",
                                   "set debuginfod enabled off", "-ex", "break repeated.huc0:6",
                                   "-ex", "run", "-ex", "print total", "-ex", "next", "-ex",
                                   "print total", p.options.output.string()});
    test::success(result);
    for (auto expected : {"repeated.huc0:6", "$1 = 21", "$2 = 42"})
        if (result.message.find(expected) == std::string::npos)
            throw std::runtime_error(result.message);
}
#endif

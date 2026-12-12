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

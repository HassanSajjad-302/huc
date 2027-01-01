#pragma once
#include "huc/huc1/Compiler.h"
#include "support/Programs.h"

namespace test::staging {
using namespace huc;
inline Huc1ExpandResult expand(std::string_view program, uint64_t steps = 1000000) {
    Huc1ExpandRequest request;
    request.root = "sample.huc1";
    request.overlays[request.root] = "module sample;\n" + std::string(program);
    request.limits.instructions = steps;
    return huc1_expand(request);
}
inline std::string success(const Huc1ExpandResult &s) {
    if (!s.succeeded()) {
        std::string message;
        for (auto &d : s.diagnostics())
            message += render(d, s.sources());
        throw std::runtime_error(message);
    }
    return std::string(s.output());
}
inline void run(std::string_view input) {
    auto output = success(expand(input));
    test::Program program(OptimizationLevel::O0);
    program.source(output);
    program.compile();
    CHECK(program.run().empty());
}

inline void error(std::string_view code, D expected) {
    auto s = expand(code);
    if (s.succeeded() || s.diagnostics().empty() || s.diagnostics().back().id != expected) {
        if (!s.diagnostics().empty())
            throw std::runtime_error(render(s.diagnostics().back(), s.sources()));
        throw std::runtime_error(std::string("unexpected output: ") + std::string(s.output()));
    }
}

} // namespace test::staging

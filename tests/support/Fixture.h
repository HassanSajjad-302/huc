#pragma once
#include "huc/front/Check.h"
#include "huc/front/Mir.h"
#include "support/Test.h"
#include <algorithm>

namespace test {
// GCC needs the annotation on the constructors for discarded temporaries.
struct [[nodiscard]] Fixture {
    huc::Sources sources;
    huc::Diagnostics diags;
    huc::front::Program program;
    huc::mir::Unit ir;
    huc::foreign::Session foreign;
    [[nodiscard("check the fixture with valid() or expect()")]]
    explicit Fixture(const huc::AnalysisRequest &request)
        : sources(request.overlays), diags(request.warnings),
          foreign(sources, diags, {.emit = false}) {
        huc::front::check(program, sources, diags, foreign, request);
        ir = huc::mir::lower(program, sources, diags);
    }
    [[nodiscard("check the fixture with valid() or expect()")]]
    explicit Fixture(std::string text)
        : Fixture(huc::AnalysisRequest{.root = "test.huc0",
                                       .overlays = {{"test.huc0", "module test;\n" + text}}}) {}
    std::string messages() const {
        std::string result;
        for (auto &d : diags.all())
            result += huc::render(d, sources);
        return result;
    }
    [[nodiscard("use CHECK(...) or expect()")]] bool has(huc::D id) const {
        return std::any_of(diags.all().begin(), diags.all().end(),
                           [&](auto &d) { return d.id == id; });
    }
    void expect(huc::D id) const {
        if (!has(id))
            throw std::runtime_error("expected " + std::string(huc::diag::lookup(id).code) + "\n" +
                                     messages());
    }
    void valid() const {
        if (diags.failed())
            throw std::runtime_error(messages());
    }
    huc::front::SymbolId symbol(std::string name) const {
        return program.registry.at("test::" + name);
    }
};
} // namespace test

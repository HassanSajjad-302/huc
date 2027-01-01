#pragma once
#include "driver/Link.h"
#include "huc/huc0/Compiler.h"
#include "support/Test.h"
#include <fstream>
#include <sstream>

namespace test {
inline std::string read(const std::filesystem::path &path) {
    std::ifstream input(path, std::ios::binary);
    if (!input)
        throw std::runtime_error("cannot read " + path.string());
    return {std::istreambuf_iterator<char>(input), {}};
}

inline std::string messages(const huc::Analysis &snapshot, bool json = false) {
    std::string text;
    for (auto &d : snapshot.diagnostics())
        text += render(d, snapshot.sources(), json);
    return text;
}
inline void valid(const huc::Analysis &snapshot) {
    if (!snapshot.succeeded())
        throw std::runtime_error(messages(snapshot));
}
inline void success(const huc::driver::ProcessResult &r) {
    if (r.status)
        throw std::runtime_error("exit " + std::to_string(r.status) + "\n" + r.message);
}
struct Program {
    Directory tmp;
    huc::Huc0CompileRequest request;
    huc::driver::LinkOptions options;
    explicit Program(huc::OptimizationLevel level) {
        request.optimization = level;
        request.require_entry = true;
        request.emit_object = true;
        request.emit_bitcode = true;
        request.output_directory = tmp.path / "out";
        options.output = tmp.path / "program";
    }
    void source(std::string source) {
        request.root = tmp.path / "main.huc0";
        request.overlays[request.root] = std::move(source);
    }
    huc::Huc0CompileResult compile() {
        auto result = huc::huc0_compile(request);
        valid(result.analysis);
        options.object = result.find(huc::ArtifactKind::Object).value();
        return result;
    }
    std::string run() {
        success(huc::driver::link(options));
        auto result = huc::driver::execute({"timeout", "10s", options.output.string()});
        success(result);
        return result.message;
    }
};
void printer_roundtrip(const huc::AnalysisRequest &);
void discover();
} // namespace test

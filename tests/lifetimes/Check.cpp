#include "huc/analysis/Analysis.h"
#include <exception>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>

// One analysis per source. Length-prefixed input preserves exact line numbers
// and makes the tests independent of temporary source paths and CLI formatting.
namespace test {
int lifetime_batch() {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    unsigned id;
    size_t size;
    while (std::cin >> id >> size) {
        if (std::cin.get() != '\n')
            return 2;
        std::string source(size, '\0');
        if (!std::cin.read(source.data(), size))
            return 2;
        try {
            huc::AnalysisRequest request{.root = "test.huc0"};
            request.overlays[request.root] = std::move(source);
            auto result = huc::huc0_analyze(request);
            auto line = [&](huc::Span span) {
                return span ? result.sources()[span.file].locate(span.begin).line : 0u;
            };
            std::string_view error = "ok", note = "-";
            unsigned use = 0, cause = 0;
            for (auto &d : result.diagnostics()) {
                if (!d.is_error())
                    continue;
                if (error != "ok")
                    return 3;
                error = huc::diag::lookup(d.id).code;
                use = line(d.span);
                if (!d.notes.empty()) {
                    note = huc::diag::lookup(d.notes[0].id).code;
                    cause = line(d.notes[0].span);
                }
            }
            if (result.succeeded() != (error == "ok"))
                return 3;
            std::cout << id << ' ' << error << ' ' << use << ' ' << note << ' ' << cause << '\n';
        } catch (const std::exception &ex) {
            std::cerr << "Analysis failed for input " << id << " (" << ex.what() << ")\n";
            return 4;
        }
    }
    return std::cin.eof() ? 0 : 2;
}
} // namespace test

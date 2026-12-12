#pragma once
#include "huc/common/Diagnostics.h"
#include <filesystem>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

namespace huc {
enum class OptimizationLevel { O0, O1, O2, O3 };
struct TargetConfig {
    std::string triple = "x86_64-unknown-linux-gnu";
    std::string cpu = "x86-64";
    auto operator<=>(const TargetConfig &) const = default;
};
struct CSettings {
    std::vector<std::filesystem::path> include_paths;
    std::vector<std::string> definitions;
    std::filesystem::path sysroot;
    auto operator<=>(const CSettings &) const = default;
};
struct AnalysisRequest {
    std::filesystem::path root;
    std::vector<std::filesystem::path> import_roots;
    Overlays overlays;
    TargetConfig target;
    std::optional<CSettings> c_settings;
    std::optional<std::filesystem::path> dependency_record;
    std::optional<OptimizationLevel> optimization;
    WarningOptions warnings;
    std::stop_token cancellation;
    bool require_entry = false;
    uint64_t revision = 0; // Opaque caller token for an immutable set of buffers.
};
struct Cancelled {};
inline void poll(std::stop_token token) {
    if (token.stop_requested())
        throw Cancelled{};
}
} // namespace huc

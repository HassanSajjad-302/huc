#pragma once
#include "huc/common/Artifact.h"
#include "huc/common/Options.h"
#include <functional>
namespace huc {
struct PendingOutput {
    Artifact target;
    std::string_view bytes;
};

void publish(std::span<const PendingOutput>, std::vector<Artifact> &, Diagnostics &,
             std::stop_token, const std::function<bool(const std::filesystem::path &)> &is_input);
} // namespace huc

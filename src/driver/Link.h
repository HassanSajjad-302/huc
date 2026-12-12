#pragma once
#include "huc/common/Options.h"

namespace huc::driver {
struct LinkOptions {
    TargetConfig target;
    std::filesystem::path sysroot;
    std::filesystem::path object;
    std::filesystem::path output;
    std::vector<std::string> libraries;
};
struct ProcessResult {
    int status;
    std::string message;
};
ProcessResult execute(std::vector<std::string> args);
ProcessResult link(const LinkOptions &);
} // namespace huc::driver

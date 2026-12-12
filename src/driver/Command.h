#pragma once
#include <iosfwd>
#include <span>
#include <string>

namespace huc::driver {
// Arguments exclude argv[0]. Isolated streams make driver invocations
// testable on independent worker threads in the same process.
int run(std::span<const std::string>, std::ostream &output, std::ostream &errors);
} // namespace huc::driver

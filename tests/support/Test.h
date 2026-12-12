#pragma once
#include <filesystem>
#include <functional>
#include <source_location>
#include <stdexcept>
#include <string>
#include <vector>

namespace test {
struct Case {
    std::string name;
    std::function<void()> run;
};
std::vector<Case> &cases();
struct Register {
    Register(const char *name, void (*fn)()) { cases().push_back({name, fn}); }
};
inline void check(bool ok, const char *condition,
                  std::source_location where = std::source_location::current()) {
    if (!ok)
        throw std::runtime_error(std::string(where.file_name()) + ":" +
                                 std::to_string(where.line()) + ": failed: " + condition);
}
struct Directory {
    std::filesystem::path path;
    Directory();
    ~Directory();
    Directory(const Directory &) = delete;
    Directory &operator=(const Directory &) = delete;
};
} // namespace test

#define TEST(name)                                                                                 \
    static void name();                                                                            \
    static test::Register register_##name(#name, &name);                                           \
    static void name()
#define CHECK(expr) test::check(static_cast<bool>(expr), #expr)

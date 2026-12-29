#include "support/Programs.h"
#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <iostream>
#include <string_view>
#include <thread>

namespace test {
int lifetime_batch();
std::vector<Case> &cases() {
    static std::vector<Case> list;
    return list;
}
Directory::Directory() {
    std::string name = (std::filesystem::temp_directory_path() / "huc-tests-XXXXXX").string();
    if (!mkdtemp(name.data()))
        throw std::runtime_error("cannot create temporary directory");
    path = name;
}
Directory::~Directory() {
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
}
} // namespace test

// One process exercises reentrancy of all libraries. No worker changes the
// current directory, compiler options, or other process-wide state.
int main(int argc, char **argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--lifetime-batch")
        return test::lifetime_batch();
    std::string filter, skip;
    unsigned jobs = std::clamp(std::thread::hardware_concurrency(), 1u, 8u), repeat = 1;
    for (int i = 1; i < argc; ++i) {
        std::string_view arg = argv[i];
        if (arg == "--filter" && i + 1 < argc)
            filter = argv[++i];
        else if (arg == "--skip" && i + 1 < argc)
            skip = argv[++i];
        else if (arg == "--jobs" && i + 1 < argc)
            jobs = std::clamp(std::atoi(argv[++i]), 1, 128);
        else if (arg == "--repeat" && i + 1 < argc)
            repeat = std::max(1, std::atoi(argv[++i]));
        else {
            std::cerr << "usage: huc_tests [--jobs N] [--filter text] [--skip text] [--repeat N]\n";
            return 2;
        }
    }
    test::discover();
    auto tests = test::cases();
    std::erase_if(tests, [&](auto &t) {
        return t.name.find(filter) == std::string::npos ||
               (!skip.empty() && t.name.find(skip) != std::string::npos);
    });
    std::sort(tests.begin(), tests.end(), [](auto &x, auto &y) { return x.name < y.name; });
    if (tests.empty()) {
        std::cerr << "no matching tests\n";
        return 2;
    }
    std::atomic<size_t> next = 0;
    std::vector<std::string> failures(tests.size() * repeat);
    jobs = std::min<size_t>(jobs, failures.size());
    {
        std::vector<std::jthread> workers;
        for (unsigned worker = 0; worker < jobs; ++worker) {
            workers.emplace_back([&]() {
                for (;;) {
                    size_t index = next.fetch_add(1, std::memory_order_relaxed);
                    if (index >= failures.size())
                        return;
                    try {
                        tests[index % tests.size()].run();
                    } catch (const std::exception &e) {
                        failures[index] = e.what();
                    } catch (...) {
                        failures[index] = "unexpected exception";
                    }
                }
            });
        }
    }
    unsigned failed = 0;
    for (size_t i = 0; i < failures.size(); ++i)
        if (!failures[i].empty()) {
            ++failed;
            std::cerr << "FAIL " << tests[i % tests.size()].name << "\n" << failures[i] << '\n';
        }
    std::cout << failures.size() - failed << " passed, " << failed << " failed, " << jobs
              << " worker threads\n";
    return failed ? 1 : 0;
}

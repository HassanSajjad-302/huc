#include "driver/Link.h"
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

namespace huc::driver {
ProcessResult execute(std::vector<std::string> args) {
    std::vector<char *> argv;
    for (auto &arg : args)
        argv.push_back(arg.data());
    argv.push_back(nullptr);
    int channel[2];
    if (pipe2(channel, O_CLOEXEC) < 0)
        return {-1, std::strerror(errno)};
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, channel[1], STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&actions, channel[1], STDERR_FILENO);
    pid_t pid{};
    int error = posix_spawnp(&pid, argv[0], &actions, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    close(channel[1]);
    if (error) {
        close(channel[0]);
        return {-1, std::strerror(error)};
    }
    std::string log;
    char buffer[4096];
    for (;;) {
        auto n = read(channel[0], buffer, sizeof(buffer));
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            break;
        log.append(buffer, n);
    }
    close(channel[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0)
        if (errno != EINTR)
            return {-1, std::strerror(errno)};
    return {WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status), std::move(log)};
}

ProcessResult link(const LinkOptions &o) {
    std::error_code ec;
    if (!o.output.parent_path().empty())
        std::filesystem::create_directories(o.output.parent_path(), ec);
    if (ec)
        return {-1, ec.message()};
    std::vector<std::string> cmd{HUC_CLANG_PATH, "--ld-path=" HUC_LLD_PATH,
                                 "--target=" + o.target.triple};
    if (!o.sysroot.empty())
        cmd.push_back("--sysroot=" + o.sysroot.string());
    cmd.push_back(std::filesystem::absolute(o.object).string());
    cmd.insert(cmd.end(), o.libraries.begin(), o.libraries.end());
    cmd.push_back("-o");
    cmd.push_back(o.output.string());
    return execute(std::move(cmd));
}
} // namespace huc::driver

#include "common/Publish.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/raw_ostream.h"
#include <set>

namespace huc {
namespace fs = std::filesystem;
// Write all artifacts to sibling temporary files before publishing any.
// A source error, failed write or cancellation leaves existing files alone.
void publish(std::span<const PendingOutput> files, std::vector<Artifact> &artifacts,
             Diagnostics &diagnostics, std::stop_token cancellation,
             const std::function<bool(const fs::path &)> &is_input) {
    std::set<fs::path> names;
    std::vector<llvm::sys::fs::TempFile> temporary;
    temporary.reserve(files.size());
    size_t done = 0;
    auto cleanup = llvm::scope_exit([&] {
        for (size_t i = done; i < temporary.size(); ++i)
            llvm::consumeError(temporary[i].discard());
    });
    auto fail = [&](const fs::path &path, std::string reason) {
        diagnostics.report(D::err_output, {}, {path.string(), std::move(reason)});
    };
    for (auto &file : files) {
        auto &path = file.target.path;
        if (is_input(path))
            return fail(path, "output would overwrite a source input");
        if (!names.insert(Sources::normalize(path)).second)
            return fail(path, "two compiler outputs have the same path");
        std::error_code ec;
        if (!path.parent_path().empty())
            fs::create_directories(path.parent_path(), ec);
        if (ec)
            return fail(path, ec.message());
        if (fs::exists(path, ec) && !fs::is_regular_file(path, ec))
            return fail(path, "expected a regular output file");
        if (ec)
            return fail(path, ec.message());
        auto tmp = llvm::sys::fs::TempFile::create(path.string() + ".tmp-%%%%%%");
        if (!tmp)
            return fail(path, llvm::toString(tmp.takeError()));
        temporary.push_back(std::move(*tmp));
        llvm::raw_fd_ostream stream(temporary.back().FD, false);
        stream.write(file.bytes.data(), file.bytes.size());
        stream.flush();
        if (stream.has_error()) {
            auto error = stream.error();
            stream.clear_error();
            return fail(path, error.message());
        }
    }
    poll(cancellation);
    for (auto &file : files) {
        auto &target = file.target;
        if (auto error = temporary[done++].keep(target.path.string()))
            return fail(target.path, llvm::toString(std::move(error)));
        artifacts.push_back(target);
    }
}
} // namespace huc

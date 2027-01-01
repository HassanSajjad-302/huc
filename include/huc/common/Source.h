#pragma once
#include "huc/common/Id.h"
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace huc {
using FileId = Id<struct FileTag>;
using OriginId = Id<struct OriginTag>;
using ModuleId = Id<struct ModuleTag>;

struct Span {
    FileId file;
    uint32_t begin = 0;
    uint32_t end = 0;
    constexpr explicit operator bool() const { return bool(file); }
    auto operator<=>(const Span &) const = default;
    Span through(Span last) const {
        if (last.file != file || last.end < begin)
            return *this;
        return {file, begin, last.end};
    }
};

struct Origin {
    Span site;
    OriginId parent;
    std::string description;
    std::vector<OriginId> alternatives; // Additional paths from an insertion or shared declaration.
    std::optional<uint32_t> iteration;  // Zero-based round of a source loop.
    // A builder argument was written by the caller. It keeps the C context
    // there, which is empty outside generated code.
    std::optional<OriginId> written;
};

struct LineColumn {
    uint32_t line = 1;
    uint32_t column = 1;
};

struct SourceFile {
    std::filesystem::path path;
    std::string logical_name;
    std::shared_ptr<const std::string> buffer;
    std::vector<uint32_t> lines;
    OriginId origin;

    LineColumn locate(uint32_t byte) const;
    uint32_t offset(LineColumn position) const;
    std::string_view line(uint32_t number) const;
};

using Overlays = std::map<std::filesystem::path, std::string>;

class Sources {
  public:
    explicit Sources(Overlays overlays = {});
    static std::filesystem::path normalize(const std::filesystem::path &path);
    bool exists(const std::filesystem::path &) const;
    FileId load(const std::filesystem::path &, std::string &error);
    FileId add(std::filesystem::path, std::string bytes, OriginId origin = {});
    // A compiler-created buffer has no disk identity. Reusing a display
    // name neither aliases another buffer nor hides an input file.
    FileId add_buffer(std::string name, std::string bytes, OriginId origin = {});
    std::optional<FileId> find(const std::filesystem::path &) const;
    void set_module(FileId id, std::string name, std::string_view extension = ".huc0");
    const SourceFile &operator[](FileId id) const { return files_[id]; }
    const auto &files() const { return files_; }
    const auto &overlays() const { return overlays_; }
    std::string_view text(Span span) const;
    Table<OriginId, Origin> origins;
    std::vector<OriginId> trace(OriginId) const;

  private:
    Overlays overlays_;
    std::map<std::filesystem::path, FileId> ids_;
    Table<FileId, SourceFile> files_;
};
} // namespace huc

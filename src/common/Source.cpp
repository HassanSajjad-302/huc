#include "huc/common/Source.h"
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fstream>
#include <limits>
#include <set>
#include <stdexcept>

namespace huc {
namespace fs = std::filesystem;

LineColumn SourceFile::locate(uint32_t byte) const {
    auto next = std::upper_bound(lines.begin(), lines.end(), byte);
    return {static_cast<uint32_t>(next - lines.begin()), byte - next[-1] + 1};
}

uint32_t SourceFile::offset(LineColumn pos) const {
    if (!pos.line || pos.line > lines.size())
        return buffer->size();
    return lines[pos.line - 1] +
           std::min<uint32_t>(pos.column ? pos.column - 1 : 0, line(pos.line).size());
}

std::string_view SourceFile::line(uint32_t n) const {
    if (!n || n > lines.size())
        return {};
    auto start = lines[n - 1];
    auto end = n == lines.size() ? buffer->size() : lines[n] - 1;
    if (end > start && (*buffer)[end - 1] == '\r')
        --end;
    return std::string_view(*buffer).substr(start, end - start);
}

fs::path Sources::normalize(const fs::path &p) {
    std::error_code ec;
    auto result = fs::weakly_canonical(fs::absolute(p, ec), ec);
    return ec ? p.lexically_normal() : result;
}

Sources::Sources(Overlays overlays) {
    for (auto &[name, data] : overlays)
        overlays_[normalize(name)] = std::move(data);
}

bool Sources::exists(const fs::path &p) const {
    std::error_code ec;
    return overlays_.contains(normalize(p)) || fs::is_regular_file(p, ec);
}

std::optional<FileId> Sources::find(const fs::path &p) const {
    auto it = ids_.find(normalize(p));
    if (it == ids_.end())
        return std::nullopt;
    return it->second;
}

FileId Sources::load(const fs::path &p, std::string &error) {
    auto path = normalize(p);
    if (auto file = find(path))
        return *file;
    if (auto it = overlays_.find(path); it != overlays_.end())
        return add(path, it->second);
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) {
        error = std::strerror(errno);
        return {};
    }
    auto size = file.tellg();
    if (size < 0 || static_cast<uint64_t>(size) >= UINT32_MAX) {
        error = "invalid input size";
        return {};
    }
    std::string buffer(static_cast<size_t>(size), '\0');
    if (!file.seekg(0).read(buffer.data(), size)) {
        error = "incomplete read";
        return {};
    }
    return add(path, std::move(buffer));
}

FileId Sources::add(fs::path path, std::string data, OriginId origin) {
    path = normalize(path);
    auto id = add_buffer(path.filename().string(), std::move(data), origin);
    files_[id].path = path;
    ids_[path] = id;
    return id;
}

FileId Sources::add_buffer(std::string name, std::string data, OriginId origin) {
    if (data.size() >= UINT32_MAX)
        throw std::length_error("input exceeds 4 GiB");
    auto file = SourceFile{
        {}, std::move(name), std::make_shared<const std::string>(std::move(data)), {0}, origin};
    for (uint32_t i = 0; i < file.buffer->size(); ++i)
        if ((*file.buffer)[i] == '\n')
            file.lines.push_back(i + 1);
    return files_.add(std::move(file));
}

void Sources::set_module(FileId id, std::string name, std::string_view extension) {
    std::replace(name.begin(), name.end(), '.', '/');
    files_[id].logical_name = name + std::string(extension);
}

std::string_view Sources::text(Span span) const {
    if (!span)
        return {};
    return std::string_view(*files_[span.file].buffer).substr(span.begin, span.end - span.begin);
}
std::vector<OriginId> Sources::trace(OriginId origin) const {
    std::vector<OriginId> result;
    std::vector<OriginId> pending{origin};
    std::set<OriginId> visited;
    while (!pending.empty()) {
        auto id = pending.back();
        pending.pop_back();
        if (!id || !visited.insert(id).second)
            continue;
        result.push_back(id);
        auto &item = origins[id];
        pending.insert(pending.end(), item.alternatives.rbegin(), item.alternatives.rend());
        pending.push_back(item.parent);
    }
    return result;
}
} // namespace huc

#pragma once

#include "huc/common/Options.h"
#include <algorithm>

namespace huc {
// Build once, then query only the immutable files of this snapshot.
// Ranges are half-open. Equal ranges can have multiple origins or results.
template <class T> class SpanIndex {
    struct Entry {
        Span span;
        T value;
        uint32_t prefix_end = 0;
    };
    std::map<FileId, std::vector<Entry>> files;

  public:
    void add(Span span, T value) {
        if (span && span.begin < span.end)
            files[span.file].push_back({span, std::move(value)});
    }
    void finish(std::stop_token cancellation = {}) {
        for (auto &[id, entries] : files) {
            poll(cancellation);
            std::stable_sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b) {
                return a.span.begin == b.span.begin ? a.span.end > b.span.end
                                                    : a.span.begin < b.span.begin;
            });
            uint32_t extent = 0;
            for (auto &entry : entries)
                entry.prefix_end = extent = std::max(extent, entry.span.end);
        }
    }

    // Visit intersections from the last starting position backwards.
    // prefix_end skips earlier subtrees, including those in an outer scope.
    template <class Visit> void overlapping(Span query, Visit visit) const {
        auto it = files.find(query.file);
        if (it == files.end() || query.begin >= query.end)
            return;
        auto &v = it->second;
        auto at = std::lower_bound(v.begin(), v.end(), query.end,
                                   [](const Entry &e, uint32_t end) { return e.span.begin < end; });
        while (at != v.begin()) {
            auto &entry = *--at;
            if (entry.prefix_end <= query.begin)
                break;
            if (entry.span.end > query.begin && !visit(entry.value))
                break;
        }
    }
    std::optional<T> innermost(FileId file, uint32_t offset) const {
        std::optional<T> result;
        if (offset != UINT32_MAX)
            overlapping({file, offset, offset + 1}, [&](const T &v) {
                result = v;
                return false;
            });
        return result;
    }
};
} // namespace huc

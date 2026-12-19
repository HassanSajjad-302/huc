#include "huc/huc0/InstructionMap.h"
#include "common/SpanIndex.h"
#include <algorithm>
#include <mutex>
#include <stdexcept>

namespace huc {
struct InstructionMap::State {
    std::vector<InstructionRange> ranges;
    mutable std::once_flag ready;
    mutable SpanIndex<size_t> reverse;

    explicit State(std::vector<InstructionRange> entries) : ranges(std::move(entries)) {
        uint64_t end = 0;
        for (auto &range : ranges) {
            if (range.begin < end || range.end <= range.begin || !range.site)
                throw std::invalid_argument("invalid IR instruction range");
            end = range.end;
        }
    }
    // Emitting a map for a command-line build does not need the inverse
    // index. Readers sharing the same result build it just once.
    const SpanIndex<size_t> &index() const {
        std::call_once(ready, [&] {
            SpanIndex<size_t> result;
            for (size_t i = 0; i < ranges.size(); ++i)
                result.add(ranges[i].site, i);
            result.finish();
            reverse = std::move(result);
        });
        return reverse;
    }
};

InstructionMap::InstructionMap(std::vector<InstructionRange> ranges)
    : state_(std::make_shared<State>(std::move(ranges))) {
}

std::span<const InstructionRange> InstructionMap::ranges() const & {
    if (state_)
        return state_->ranges;
    return {};
}
std::optional<InstructionRange> InstructionMap::at(uint64_t offset) const {
    auto entries = ranges();
    auto it = std::upper_bound(entries.begin(), entries.end(), offset,
                               [](uint64_t pos, const InstructionRange &r) { return pos < r.end; });
    if (it == entries.end() || offset < it->begin)
        return {};
    return *it;
}
std::vector<InstructionRange> InstructionMap::for_source(Span selection) const {
    std::vector<InstructionRange> result;
    if (state_ && selection && selection.begin < selection.end) {
        state_->index().overlapping(selection, [&](size_t i) {
            result.push_back(state_->ranges[i]);
            return true;
        });
        std::sort(result.begin(), result.end());
    }
    return result;
}
} // namespace huc

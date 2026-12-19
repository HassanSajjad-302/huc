#pragma once

#include "huc/common/Source.h"
#include <span>

namespace huc {
// Half-open byte range in the printed LLVM IR. site refers to the
// immutable sources of the same compilation. An enclosing function is
// only an approximation if optimization discarded the exact origin.
struct InstructionRange {
    uint64_t begin, end;
    Span site;
    bool function_fallback = false;
    auto operator<=>(const InstructionRange &) const = default;
};

class InstructionMap {
  public:
    InstructionMap() = default;
    explicit InstructionMap(std::vector<InstructionRange>);
    // The view stays valid while a copy of this map is alive.
    std::span<const InstructionRange> ranges() const &;
    std::span<const InstructionRange> ranges() const && = delete;
    std::optional<InstructionRange> at(uint64_t ir_offset) const;
    // All instructions whose source range intersects the selection, in
    // emitted order. An empty selection has no matches.
    std::vector<InstructionRange> for_source(Span selection) const;

  private:
    struct State;
    std::shared_ptr<const State> state_;
};
} // namespace huc

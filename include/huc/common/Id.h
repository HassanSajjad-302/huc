#pragma once
#include <cassert>
#include <compare>
#include <cstdint>
#include <deque>
#include <functional>
#include <limits>
#include <utility>

namespace huc {
// Indices are valid only in the owning compilation snapshot. Keep kinds disjoint.
template <class Tag> struct Id {
    static constexpr auto invalid = std::numeric_limits<std::uint32_t>::max();
    std::uint32_t index = invalid;
    constexpr explicit operator bool() const noexcept { return index != invalid; }
    constexpr auto operator<=>(const Id &) const = default;
};

template <class Key, class Value> class Table {
    std::deque<Value> data_;

  public:
    Key add(Value value = {}) {
        assert(data_.size() < Key::invalid);
        Key id{static_cast<std::uint32_t>(data_.size())};
        data_.push_back(std::move(value));
        return id;
    }
    Value &operator[](Key id) { return data_.at(id.index); }
    const Value &operator[](Key id) const { return data_.at(id.index); }
    std::size_t size() const { return data_.size(); }
    auto begin() const { return data_.begin(); }
    auto end() const { return data_.end(); }
};
} // namespace huc

template <class Tag> struct std::hash<huc::Id<Tag>> {
    std::size_t operator()(huc::Id<Tag> id) const noexcept { return id.index; }
};

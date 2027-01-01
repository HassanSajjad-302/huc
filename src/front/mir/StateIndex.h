#pragma once
#include "huc/front/Mir.h"

namespace huc::mir {
// Block states share one ordering for a whole pass. The final verifier
// builds its own index after elaboration, when direct parts may include
// siblings that never needed independent cleanup in the source.
class StateIndex {
    std::vector<uint32_t> columns;
    std::vector<PlaceId> keys;

  public:
    explicit StateIndex(const Body &body) : columns(body.places.size(), PlaceId::invalid) {
        for (uint32_t i = 0; i < body.places.size(); ++i) {
            PlaceId id{i};
            auto &p = body.places[id];
            if (!p.tracked &&
                !(body.stage == Stage::Final &&
                  (p.parent || p.storage == Storage::Receiver || body.parts.contains(id))))
                continue;
            columns[i] = keys.size();
            keys.push_back(id);
        }
    }
    std::span<const PlaceId> places() const { return keys; }
    size_t size() const { return keys.size(); }
    template <class T> struct Row {
        const StateIndex &index;
        std::vector<T> &cells;
        T &operator[](PlaceId place) const { return cells.at(index.columns.at(place.index)); }
    };
    template <class T> Row<T> row(std::vector<T> &values) const { return {*this, values}; }
};
} // namespace huc::mir

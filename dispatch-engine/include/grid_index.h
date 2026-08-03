#pragma once

#include <cstddef>
#include <cstdint>
#include <queue>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ghostfleet {

// Uniform grid over (lat, lon) points for k-nearest-neighbor queries via
// expanding-ring search; used to prune candidates before exact routing
// (see ReversedDijkstra). Projects onto a local plane using a fixed
// reference latitude — negligible error at single-city scale.
class GridIndex {
  public:
    struct Neighbor {
        std::uint64_t id;
        double distance_m;
    };

    // cell_size_m: grid cell edge length, tune to expected point density.
    explicit GridIndex(double cell_size_m);

    // Upsert: relocates `id` if already present.
    void insert(std::uint64_t id, double lat, double lon);
    void remove(std::uint64_t id);

    // Ascending by distance; fewer than k if the index holds fewer points.
    std::vector<Neighbor> kNearest(double lat, double lon, std::size_t k) const;

    std::size_t size() const { return Positions.size(); }
    bool contains(std::uint64_t id) const {
        return Positions.find(id) != Positions.end();
    }

    // Local-plane (meters) projection around Cluj-Napoca; exposed so callers can
    // do their own geometry (e.g. point-to-road-segment distance) in the same frame.
    static std::pair<double, double> project(double lat, double lon);

  private:
    struct CellKey {
        long long x = 0;
        long long y = 0;
        bool operator==(const CellKey &other) const {
            return x == other.x and y == other.y;
        }
    };
    struct CellKeyHash {
        std::size_t operator()(const CellKey &key) const;
    };
    using DistId = std::pair<double, std::uint64_t>; // (distance_m, id)

    CellKey cellOf(double x, double y) const;
    void visitCell(const CellKey &key, double qx, double qy, std::size_t k,
                   std::priority_queue<DistId> &heap) const;

    double CellSizeM;
    std::unordered_map<std::uint64_t, std::pair<double, double>>
        Positions; // id -> (lat, lon)
    std::unordered_map<std::uint64_t, CellKey>
        PositionCell; // id -> its bucket, for remove()
    std::unordered_map<CellKey, std::vector<std::uint64_t>, CellKeyHash> Cells;

    // Bounding box of every occupied cell; only grows. Caps the ring search
    // so it terminates even when fewer than k points are indexed.
    bool HasBounds = false;
    long long MinCellX = 0, MaxCellX = 0, MinCellY = 0, MaxCellY = 0;
};

} // namespace ghostfleet

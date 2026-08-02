#include "grid_index.h"

#include <algorithm>
#include <cmath>

namespace ghostfleet {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr double kMetersPerDegLat = 111320.0;
constexpr double kReferenceLatDeg =
    46.7712; // Cluj-Napoca; fixes the lon scale factor
} // namespace

std::size_t GridIndex::CellKeyHash::operator()(const CellKey &key) const {
    const std::size_t h1 = std::hash<long long>{}(key.x);
    const std::size_t h2 = std::hash<long long>{}(key.y);
    return h1 ^ (h2 + 0x9e3779b97f4a7c15ULL + (h1 << 6) + (h1 >> 2));
}

GridIndex::GridIndex(double cell_size_m) : CellSizeM(cell_size_m) {}

std::pair<double, double> GridIndex::project(double lat, double lon) const {
    const double metersPerDegLon =
        kMetersPerDegLat * std::cos(kReferenceLatDeg * kPi / 180.0);
    return {lon * metersPerDegLon, lat * kMetersPerDegLat};
}

GridIndex::CellKey GridIndex::cellOf(double x, double y) const {
    return CellKey{static_cast<long long>(std::floor(x / CellSizeM)),
                   static_cast<long long>(std::floor(y / CellSizeM))};
}

void GridIndex::insert(std::uint64_t id, double lat, double lon) {
    remove(id); // upsert: relocate if already present

    Positions[id] = {lat, lon};
    const auto [x, y] = project(lat, lon);
    const CellKey key = cellOf(x, y);
    PositionCell[id] = key;
    Cells[key].push_back(id);

    if (!HasBounds) {
        MinCellX = MaxCellX = key.x;
        MinCellY = MaxCellY = key.y;
        HasBounds = true;
    } else {
        MinCellX = std::min(MinCellX, key.x);
        MaxCellX = std::max(MaxCellX, key.x);
        MinCellY = std::min(MinCellY, key.y);
        MaxCellY = std::max(MaxCellY, key.y);
    }
}

void GridIndex::remove(std::uint64_t id) {
    const auto posIt = Positions.find(id);
    if (posIt == Positions.end())
        return;

    const auto cellIt = PositionCell.find(id);
    if (cellIt != PositionCell.end()) {
        const auto bucketIt = Cells.find(cellIt->second);
        if (bucketIt != Cells.end()) {
            auto &bucket = bucketIt->second;
            bucket.erase(std::remove(bucket.begin(), bucket.end(), id),
                         bucket.end());
            if (bucket.empty())
                Cells.erase(bucketIt);
        }
        PositionCell.erase(cellIt);
    }
    Positions.erase(posIt);
}

void GridIndex::visitCell(const CellKey &key, double qx, double qy,
                          std::size_t k,
                          std::priority_queue<DistId> &heap) const {
    const auto it = Cells.find(key);
    if (it == Cells.end())
        return;

    for (const auto id : it->second) {
        const auto &pos = Positions.at(id);
        const auto [x, y] = project(pos.first, pos.second);
        const double dist = std::hypot(x - qx, y - qy);

        if (heap.size() < k) {
            heap.emplace(dist, id);
        } else if (dist < heap.top().first) {
            heap.pop();
            heap.emplace(dist, id);
        }
    }
}

std::vector<GridIndex::Neighbor> GridIndex::kNearest(double lat, double lon,
                                                     std::size_t k) const {
    std::vector<Neighbor> result;
    if (k == 0 or Positions.empty())
        return result;

    const auto [qx, qy] = project(lat, lon);
    const CellKey origin = cellOf(qx, qy);
    const double dx = qx - static_cast<double>(origin.x) * CellSizeM;
    const double dy = qy - static_cast<double>(origin.y) * CellSizeM;

    std::priority_queue<DistId> heap; // max-heap, bounded to size k

    // Every occupied cell lies within this many rings; bounds the loop even
    // when the index holds fewer than k points.
    const long long maxRing =
        std::max({origin.x - MinCellX, MaxCellX - origin.x, origin.y - MinCellY,
                  MaxCellY - origin.y}) +
        1;

    for (long long r = 0; r <= maxRing; ++r) {
        if (r == 0) {
            visitCell(origin, qx, qy, k, heap);
        } else {
            for (long long x = origin.x - r; x <= origin.x + r; ++x) {
                visitCell(CellKey{x, origin.y - r}, qx, qy, k, heap);
                visitCell(CellKey{x, origin.y + r}, qx, qy, k, heap);
            }
            for (long long y = origin.y - r + 1; y <= origin.y + r - 1; ++y) {
                visitCell(CellKey{origin.x - r, y}, qx, qy, k, heap);
                visitCell(CellKey{origin.x + r, y}, qx, qy, k, heap);
            }
        }

        if (heap.size() >= k) {
            // Min distance to any unsearched cell; stop once it beats the
            // current k-th best.
            const double minUnsearched =
                std::min({dx + static_cast<double>(r) * CellSizeM,
                          static_cast<double>(r + 1) * CellSizeM - dx,
                          dy + static_cast<double>(r) * CellSizeM,
                          static_cast<double>(r + 1) * CellSizeM - dy});
            if (minUnsearched >= heap.top().first)
                break;
        }
    }

    result.reserve(heap.size());
    while (!heap.empty()) {
        result.push_back(Neighbor{heap.top().second, heap.top().first});
        heap.pop();
    }
    std::reverse(result.begin(), result.end()); // heap pops largest-first
    return result;
}

} // namespace ghostfleet

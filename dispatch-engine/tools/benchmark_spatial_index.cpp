// Grid vs. k-d tree: agreement check + build/update/query timing. Manual
// tool, not part of the automated test suite.
#include "grid_index.h"
#include "kd_tree.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace {

using ghostfleet::GridIndex;
using ghostfleet::KdTree;

constexpr double kPi = 3.14159265358979323846;
constexpr double kMetersPerDegLat = 111320.0;
constexpr double kReferenceLatDeg = 46.7712; // Cluj-Napoca
constexpr double kLatSpanDeg = 0.08;
constexpr double kLonSpanDeg = 0.10;

double metersPerDegLon() { return kMetersPerDegLat * std::cos(kReferenceLatDeg * kPi / 180.0); }

struct LatLon {
    double lat, lon;
};

LatLon randomPoint(std::mt19937 &rng) {
    static std::uniform_real_distribution<double> latDist(46.72, 46.72 + kLatSpanDeg);
    static std::uniform_real_distribution<double> lonDist(23.55, 23.55 + kLonSpanDeg);
    return {latDist(rng), lonDist(rng)};
}

// Grid cell edge that keeps ~1 point/cell at density n over the sample area.
double cellSizeForDensity(std::size_t n) {
    const double areaM2 = (kLatSpanDeg * kMetersPerDegLat) * (kLonSpanDeg * metersPerDegLon());
    return std::sqrt(areaM2 / static_cast<double>(std::max<std::size_t>(n, 1)));
}

using IdPoint = std::pair<std::uint64_t, LatLon>;

std::vector<IdPoint> makePoints(std::size_t n, std::mt19937 &rng) {
    std::vector<IdPoint> points;
    points.reserve(n);
    for (std::uint64_t id = 1; id <= n; ++id) points.emplace_back(id, randomPoint(rng));
    return points;
}

// Simulated position updates: an existing id relocating to a new point.
std::vector<IdPoint> makeMoves(std::size_t n, int count, std::mt19937 &rng) {
    std::uniform_int_distribution<std::uint64_t> pickId(1, static_cast<std::uint64_t>(n));
    std::vector<IdPoint> moves;
    moves.reserve(count);
    for (auto i = 0; i < count; ++i) moves.emplace_back(pickId(rng), randomPoint(rng));
    return moves;
}

std::vector<LatLon> makeQueryPoints(int count, std::mt19937 &rng) {
    std::vector<LatLon> points;
    points.reserve(count);
    for (auto i = 0; i < count; ++i) points.push_back(randomPoint(rng));
    return points;
}

template <typename Neighbor>
std::vector<std::pair<std::uint64_t, double>> toPairs(const std::vector<Neighbor> &v) {
    std::vector<std::pair<std::uint64_t, double>> out;
    out.reserve(v.size());
    for (const auto &n : v) out.emplace_back(n.id, n.distance_m);
    return out;
}

template <typename Index, typename... CtorArgs>
Index buildFrom(const std::vector<IdPoint> &points, CtorArgs &&...ctorArgs) {
    Index index(std::forward<CtorArgs>(ctorArgs)...);
    for (const auto &[id, p] : points) index.insert(id, p.lat, p.lon);
    return index;
}

struct TimingStats {
    double meanMs = 0.0;
    double medianMs = 0.0;
    double p95Ms = 0.0;
};

TimingStats summarize(std::vector<double> samplesMs) {
    std::sort(samplesMs.begin(), samplesMs.end());
    TimingStats stats;
    stats.meanMs = std::accumulate(samplesMs.begin(), samplesMs.end(), 0.0) / samplesMs.size();
    stats.medianMs = samplesMs[samplesMs.size() / 2];
    stats.p95Ms = samplesMs[static_cast<std::size_t>(samplesMs.size() * 0.95)];
    return stats;
}

void printHeader() {
    std::cout << std::left << std::setw(10) << "points" << std::setw(20) << "op" << std::right
              << std::setw(12) << "mean(ms)" << std::setw(12) << "median(ms)" << std::setw(12)
              << "p95(ms)" << "\n";
}

void printRow(std::size_t n, const std::string &label, const TimingStats &stats) {
    std::cout << std::left << std::setw(10) << n << std::setw(20) << label << std::right << std::fixed
              << std::setprecision(4) << std::setw(12) << stats.meanMs << std::setw(12)
              << stats.medianMs << std::setw(12) << stats.p95Ms << "\n";
}

// Per-insert cost while building from empty: O(1) for GridIndex, grows with tree size for KdTree.
template <typename Index, typename... CtorArgs>
TimingStats timeBuild(const std::vector<IdPoint> &points, CtorArgs &&...ctorArgs) {
    Index index(std::forward<CtorArgs>(ctorArgs)...);
    std::vector<double> samplesMs;
    samplesMs.reserve(points.size());
    for (const auto &[id, p] : points) {
        const auto start = std::chrono::steady_clock::now();
        index.insert(id, p.lat, p.lon);
        const auto end = std::chrono::steady_clock::now();
        samplesMs.push_back(std::chrono::duration<double, std::milli>(end - start).count());
    }
    return summarize(samplesMs);
}

// Steady-state cost of one vehicle moving, on an already-populated index.
template <typename Index>
TimingStats timeUpdate(Index &index, const std::vector<IdPoint> &moves) {
    std::vector<double> samplesMs;
    samplesMs.reserve(moves.size());
    for (const auto &[id, p] : moves) {
        const auto start = std::chrono::steady_clock::now();
        index.insert(id, p.lat, p.lon);
        const auto end = std::chrono::steady_clock::now();
        samplesMs.push_back(std::chrono::duration<double, std::milli>(end - start).count());
    }
    return summarize(samplesMs);
}

template <typename Index>
TimingStats timeQuery(const Index &index, std::size_t k, const std::vector<LatLon> &queryPoints) {
    std::vector<double> samplesMs;
    samplesMs.reserve(queryPoints.size());
    for (const auto &p : queryPoints) {
        const auto start = std::chrono::steady_clock::now();
        const auto result = index.kNearest(p.lat, p.lon, k);
        const auto end = std::chrono::steady_clock::now();
        (void)result;
        samplesMs.push_back(std::chrono::duration<double, std::milli>(end - start).count());
    }
    return summarize(samplesMs);
}

} // namespace

int main() {
    std::mt19937 rng(42); // fixed seed for reproducibility
    constexpr std::size_t kQueryK = 8;

    std::cout << "=== Grid vs. k-d tree: agreement on kNearest results ===\n";
    {
        constexpr std::size_t n = 3000;
        const auto points = makePoints(n, rng);
        auto grid = buildFrom<GridIndex>(points, cellSizeForDensity(n));
        auto kdTree = buildFrom<KdTree>(points);
        const auto queryPoints = makeQueryPoints(200, rng);

        int trials = 0, mismatches = 0;
        for (const auto &q : queryPoints) {
            const auto gridResult = toPairs(grid.kNearest(q.lat, q.lon, kQueryK));
            const auto kdResult = toPairs(kdTree.kNearest(q.lat, q.lon, kQueryK));

            ++trials;
            bool ok = gridResult.size() == kdResult.size();
            for (std::size_t i = 0; ok and i < gridResult.size(); ++i) {
                ok = gridResult[i].first == kdResult[i].first and
                     std::abs(gridResult[i].second - kdResult[i].second) < 1e-6;
            }
            if (!ok) ++mismatches;
        }
        std::cout << (trials - mismatches) << "/" << trials
                  << " queries returned identical (id, distance) results from both structures\n\n";
    }

    const std::vector<std::size_t> scales = {100, 1000, 5000, 10000};

    std::cout << "=== Build cost: n sequential inserts into an empty index ===\n";
    printHeader();
    for (auto n : scales) {
        const auto points = makePoints(n, rng);
        printRow(n, "grid insert", timeBuild<GridIndex>(points, cellSizeForDensity(n)));
        printRow(n, "kd-tree insert", timeBuild<KdTree>(points));
    }
    std::cout << "\n";

    std::cout << "=== Steady-state single-update cost (already-populated index) ===\n";
    printHeader();
    for (auto n : scales) {
        const auto points = makePoints(n, rng);
        const auto moves = makeMoves(n, /*count=*/100, rng);
        auto grid = buildFrom<GridIndex>(points, cellSizeForDensity(n));
        auto kdTree = buildFrom<KdTree>(points);
        printRow(n, "grid update", timeUpdate(grid, moves));
        printRow(n, "kd-tree update", timeUpdate(kdTree, moves));
    }
    std::cout << "\n";

    std::cout << "=== k-NN query cost, k=" << kQueryK << " (already-populated index) ===\n";
    printHeader();
    for (auto n : scales) {
        const auto points = makePoints(n, rng);
        const auto queryPoints = makeQueryPoints(/*count=*/100, rng);
        auto grid = buildFrom<GridIndex>(points, cellSizeForDensity(n));
        auto kdTree = buildFrom<KdTree>(points);
        printRow(n, "grid query", timeQuery(grid, kQueryK, queryPoints));
        printRow(n, "kd-tree query", timeQuery(kdTree, kQueryK, queryPoints));
    }

    return 0;
}

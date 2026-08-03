#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <vector>

#include "graph.h"
#include "matching_pipeline.h"

using ghostfleet::Graph;
using ghostfleet::MatchingPipeline;

namespace {

// speed_kph = 3.6 => 1 m/s, so travel time in seconds equals length_m.
constexpr double kSpeedOneMps = 3.6;

// Mirrors GridIndex's projection so node placement maps to exact meters.
constexpr double kPi = 3.14159265358979323846;
constexpr double kMetersPerDegLat = 111320.0;
constexpr double kReferenceLatDeg = 46.7712;

double metersPerDegLon() {
    return kMetersPerDegLat * std::cos(kReferenceLatDeg * kPi / 180.0);
}

std::pair<double, double> offsetDeg(double east_m, double north_m) {
    return {north_m / kMetersPerDegLat, east_m / metersPerDegLon()};
}

// Uniform grid: shortest-path time is just Manhattan hops * kBlockM,
// an oracle independent of the engine's own pathfinding.
constexpr int kGridSize = 4;
constexpr double kBlockM = 100.0;

std::uint64_t nodeAt(int row, int col) {
    return static_cast<std::uint64_t>(row * kGridSize + col + 1);
}

int manhattanHops(int rowA, int colA, int rowB, int colB) {
    return std::abs(rowA - rowB) + std::abs(colA - colB);
}

Graph buildCityGrid() {
    Graph graph;
    for (int row = 0; row < kGridSize; ++row) {
        for (int col = 0; col < kGridSize; ++col) {
            const auto [lat, lon] =
                offsetDeg(col * kBlockM, row * kBlockM);
            graph.addNode(nodeAt(row, col), lat, lon);
        }
    }

    std::uint64_t wayId = 1;
    for (int row = 0; row < kGridSize; ++row) {
        for (int col = 0; col < kGridSize; ++col) {
            const std::uint64_t here = nodeAt(row, col);
            if (col + 1 < kGridSize) {
                const std::uint64_t east = nodeAt(row, col + 1);
                graph.addEdge(here, east, kBlockM, kSpeedOneMps, wayId);
                graph.addEdge(east, here, kBlockM, kSpeedOneMps, wayId);
                ++wayId;
            }
            if (row + 1 < kGridSize) {
                const std::uint64_t south = nodeAt(row + 1, col);
                graph.addEdge(here, south, kBlockM, kSpeedOneMps, wayId);
                graph.addEdge(south, here, kBlockM, kSpeedOneMps, wayId);
                ++wayId;
            }
        }
    }
    return graph;
}

} // namespace

TEST_CASE("static snapshot on a city grid is matched optimally, verified against brute force") {
    // 4 vehicles at the corners, 5 requests near the middle: one is left unmatched.
    const Graph graph = buildCityGrid();

    const std::vector<std::pair<int, int>> vehiclePos = {
        {0, 0}, {0, 3}, {3, 0}, {3, 3}};
    const std::vector<std::pair<int, int>> requestPos = {
        {1, 1}, {1, 2}, {2, 1}, {2, 2}, {1, 3}};

    MatchingPipeline pipeline(graph, /*cell_size_m=*/150.0);
    for (std::size_t v = 0; v < vehiclePos.size(); ++v) {
        pipeline.addVehicle(v, nodeAt(vehiclePos[v].first, vehiclePos[v].second));
    }

    std::vector<MatchingPipeline::Request> requests;
    for (std::size_t r = 0; r < requestPos.size(); ++r) {
        requests.push_back({100 + r, nodeAt(requestPos[r].first, requestPos[r].second)});
    }

    // k = vehicle count, so the grid prune can't hide candidates from MCMF.
    const auto assignments = pipeline.match(requests, /*k=*/vehiclePos.size());

    // Brute force every vehicle -> request permutation for the true optimum.
    std::vector<std::size_t> order(requestPos.size());
    std::iota(order.begin(), order.end(), 0);

    double bestCost = std::numeric_limits<double>::infinity();
    do {
        double cost = 0.0;
        for (std::size_t v = 0; v < vehiclePos.size(); ++v) {
            const auto &vp = vehiclePos[v];
            const auto &rp = requestPos[order[v]];
            cost += manhattanHops(vp.first, vp.second, rp.first, rp.second) * kBlockM;
        }
        bestCost = std::min(bestCost, cost);
    } while (std::next_permutation(order.begin(), order.end()));

    REQUIRE(assignments.size() == vehiclePos.size());

    double pipelineCost = 0.0;
    std::vector<std::uint64_t> seenVehicles, seenRequests;
    for (const auto &a : assignments) {
        pipelineCost += a.eta_s;
        seenVehicles.push_back(a.vehicle_id);
        seenRequests.push_back(a.request_id);
    }
    CHECK(pipelineCost == doctest::Approx(bestCost));

    std::sort(seenVehicles.begin(), seenVehicles.end());
    CHECK(std::adjacent_find(seenVehicles.begin(), seenVehicles.end()) == seenVehicles.end());
    std::sort(seenRequests.begin(), seenRequests.end());
    CHECK(std::adjacent_find(seenRequests.begin(), seenRequests.end()) == seenRequests.end());
}

// A* benchmark: correctness vs. Dijkstra, plus timing and nodes expanded.
// Manual tool, not part of the automated test suite.
#include "astar.h"
#include "dijkstra.h"
#include "graph.h"
#include "osm_graph_loader.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numeric>
#include <random>
#include <string>
#include <vector>

namespace {

using ghostfleet::AStar;
using ghostfleet::Dijkstra;
using ghostfleet::Graph;

constexpr double kEpsilon = 1e-6;
constexpr double kPi = 3.14159265358979323846;
constexpr double kEarthRadiusM = 6371000.0;

double toRadians(double deg) { return deg * kPi / 180.0; }

double haversineMeters(double lat1, double lon1, double lat2, double lon2) {
    const double dlat = toRadians(lat2 - lat1);
    const double dlon = toRadians(lon2 - lon1);
    const double a = std::sin(dlat / 2) * std::sin(dlat / 2) +
                      std::cos(toRadians(lat1)) * std::cos(toRadians(lat2)) *
                          std::sin(dlon / 2) * std::sin(dlon / 2);
    const double c = 2 * std::atan2(std::sqrt(a), std::sqrt(1 - a));
    return kEarthRadiusM * c;
}

// Random directed graph, `nodeCount` nodes over a city-sized bounding box,
// ~`edgeCount` edges. Edge length_m is >= the haversine distance between
// its endpoints, keeping the heuristic admissible.
Graph randomGeoGraph(int nodeCount, int edgeCount, std::mt19937 &rng) {
    Graph graph;
    std::uniform_real_distribution<double> latDist(46.72, 46.80);
    std::uniform_real_distribution<double> lonDist(23.55, 23.65);
    for (auto id = 1; id <= nodeCount; ++id) {
        graph.addNode(static_cast<std::uint64_t>(id), latDist(rng), lonDist(rng));
    }

    std::uniform_int_distribution<int> nodePick(1, nodeCount);
    std::uniform_real_distribution<double> detourFactor(1.0, 1.5);
    std::uniform_real_distribution<double> speedDist(10.0, 90.0);

    for (auto e = 0; e < edgeCount; ++e) {
        const auto from = nodePick(rng);
        const auto to = nodePick(rng);
        if (from == to) continue;
        const auto &a = graph.node(static_cast<std::uint64_t>(from));
        const auto &b = graph.node(static_cast<std::uint64_t>(to));
        const double length_m = haversineMeters(a.lat, a.lon, b.lat, b.lon) * detourFactor(rng);
        graph.addEdge(static_cast<std::uint64_t>(from), static_cast<std::uint64_t>(to), length_m,
                      speedDist(rng), /*osm_way_id=*/0);
    }
    return graph;
}

struct CorrectnessResult {
    int trials = 0;
    int failures = 0;
};

// A*'s distance must match Dijkstra's, for random (source, target) pairs.
CorrectnessResult runCorrectnessCheck(const Graph &graph, int trials, std::mt19937 &rng) {
    std::vector<std::uint64_t> ids;
    ids.reserve(graph.nodes().size());
    for (const auto &[id, node] : graph.nodes()) ids.push_back(id);
    std::uniform_int_distribution<std::size_t> pick(0, ids.size() - 1);

    Dijkstra dijkstra(graph);
    AStar astar(graph);

    CorrectnessResult result;
    for (auto t = 0; t < trials; ++t) {
        const auto source = ids[pick(rng)];
        const auto target = ids[pick(rng)];

        dijkstra.run(source);
        astar.run(source, target);

        const bool expectedReached = dijkstra.reached(target);
        auto ok = expectedReached == astar.reached();
        if (ok and expectedReached) {
            ok = std::abs(dijkstra.distanceTo(target) - astar.distance()) < kEpsilon;
        }

        ++result.trials;
        if (!ok) {
            ++result.failures;
            std::cerr << "correctness FAILURE: source=" << source << " target=" << target
                      << " dijkstra=" << dijkstra.distanceTo(target)
                      << " astar=" << astar.distance() << "\n";
        }
    }
    return result;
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

struct QueryBenchmark {
    TimingStats dijkstraTiming;
    TimingStats astarTiming;
    double dijkstraMeanExpanded = 0.0;
    double astarMeanExpanded = 0.0;
};

// Times Dijkstra (full tree) vs. A* (source->target) and tracks nodes expanded.
QueryBenchmark runQueryBenchmark(const Graph &graph, int runs, std::mt19937 &rng) {
    std::vector<std::uint64_t> ids;
    ids.reserve(graph.nodes().size());
    for (const auto &[id, node] : graph.nodes()) ids.push_back(id);
    std::uniform_int_distribution<std::size_t> pick(0, ids.size() - 1);

    Dijkstra dijkstra(graph);
    AStar astar(graph);

    std::vector<double> dijkstraMs, astarMs;
    dijkstraMs.reserve(runs);
    astarMs.reserve(runs);
    double dijkstraExpandedTotal = 0.0;
    double astarExpandedTotal = 0.0;

    for (auto i = 0; i < runs; ++i) {
        const auto source = ids[pick(rng)];
        const auto target = ids[pick(rng)];

        auto start = std::chrono::steady_clock::now();
        dijkstra.run(source);
        auto end = std::chrono::steady_clock::now();
        dijkstraMs.push_back(std::chrono::duration<double, std::milli>(end - start).count());
        dijkstraExpandedTotal += static_cast<double>(dijkstra.expandedCount());

        start = std::chrono::steady_clock::now();
        astar.run(source, target);
        end = std::chrono::steady_clock::now();
        astarMs.push_back(std::chrono::duration<double, std::milli>(end - start).count());
        astarExpandedTotal += static_cast<double>(astar.expandedCount());
    }

    QueryBenchmark result;
    result.dijkstraTiming = summarize(dijkstraMs);
    result.astarTiming = summarize(astarMs);
    result.dijkstraMeanExpanded = dijkstraExpandedTotal / runs;
    result.astarMeanExpanded = astarExpandedTotal / runs;
    return result;
}

void printRow(const std::string &label, std::size_t nodeCount, std::size_t edgeCount,
              const QueryBenchmark &bench) {
    std::cout << std::left << std::setw(26) << label << std::right << std::setw(9) << nodeCount
              << std::setw(9) << edgeCount << "\n";
    std::cout << std::fixed << std::setprecision(3);
    std::cout << "  " << std::left << std::setw(24) << "dijkstra (full tree)" << std::right
              << std::setw(12) << bench.dijkstraTiming.meanMs << " ms mean" << std::setw(14)
              << bench.dijkstraMeanExpanded << " nodes expanded (mean)\n";
    std::cout << "  " << std::left << std::setw(24) << "A* (point-to-point)" << std::right
              << std::setw(12) << bench.astarTiming.meanMs << " ms mean" << std::setw(14)
              << bench.astarMeanExpanded << " nodes expanded (mean)\n";
}

} // namespace

int main(int argc, char **argv) {
    std::mt19937 rng(42); // fixed seed for reproducibility

    std::cout << "=== A* correctness vs. Dijkstra (random geo graphs) ===\n";
    int totalTrials = 0, totalFailures = 0;
    for (auto nodeCount : {5, 20, 100}) {
        const auto graph = randomGeoGraph(nodeCount, nodeCount * 3, rng);
        const auto correctness = runCorrectnessCheck(graph, /*trials=*/200, rng);
        totalTrials += correctness.trials;
        totalFailures += correctness.failures;
    }
    std::cout << (totalTrials - totalFailures) << "/" << totalTrials
              << " (source, target) pairs matched Dijkstra\n\n";

    std::cout << "=== A* vs. Dijkstra: timing and nodes expanded ===\n";
    for (auto nodeCount : {1000, 10000, 100000}) {
        const auto graph = randomGeoGraph(nodeCount, nodeCount * 3, rng);
        const auto bench = runQueryBenchmark(graph, /*runs=*/20, rng);
        printRow("synthetic random", graph.nodeCount(), graph.edgeCount(), bench);
    }

    const std::string osmPath = argc > 1 ? argv[1] : "../../data/cluj-napoca.osm";
    std::ifstream probe(osmPath);
    if (probe.good()) {
        probe.close();
        const auto graph = ghostfleet::OsmGraphLoader::loadFromFile(osmPath);
        const auto bench = runQueryBenchmark(graph, /*runs=*/20, rng);
        printRow("cluj-napoca (real OSM)", graph.nodeCount(), graph.edgeCount(), bench);
    } else {
        std::cout << "(skipping real OSM benchmark: '" << osmPath
                  << "' not found; pass a path as argv[1])\n";
    }

    return totalFailures == 0 ? 0 : 1;
}

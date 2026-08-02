// Dijkstra benchmark: correctness vs. brute force + timing. Manual tool,
// not part of the automated test suite (see graph_stats.cpp).
#include "dijkstra.h"
#include "graph.h"
#include "osm_graph_loader.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numeric>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

using ghostfleet::Dijkstra;
using ghostfleet::Edge;
using ghostfleet::Graph;

constexpr double kEpsilon = 1e-6;

// Random directed graph, `nodeCount` nodes, ~`edgeCount` edges.
Graph randomGraph(int nodeCount, int edgeCount, std::mt19937 &rng) {
    Graph graph;
    for (auto id = 1; id <= nodeCount; ++id) graph.addNode(id, 0.0, 0.0);

    std::uniform_int_distribution<int> nodePick(1, nodeCount);
    std::uniform_real_distribution<double> lengthDist(1.0, 100.0);
    std::uniform_real_distribution<double> speedDist(10.0, 90.0);

    for (auto e = 0; e < edgeCount; ++e) {
        const auto from = nodePick(rng);
        const auto to = nodePick(rng);
        if (from == to) continue;
        graph.addEdge(static_cast<std::uint64_t>(from), static_cast<std::uint64_t>(to),
                      lengthDist(rng), speedDist(rng), /*osm_way_id=*/0);
    }
    return graph;
}

// Travel time (s) of one edge.
double edgeTravelTime(const Edge &edge) {
    if (edge.speed_kph <= 0.0) return std::numeric_limits<double>::infinity();
    return edge.length_m / (edge.speed_kph * 1000.0 / 3600.0);
}

// Brute-force shortest distances from `source` (exhaustive DFS, exponential).
// Returns node -> dist.
std::unordered_map<std::uint64_t, double> bruteForceDistances(const Graph &graph, std::uint64_t source) {
    std::unordered_map<std::uint64_t, double> best;
    if (!graph.hasNode(source)) return best;

    std::unordered_map<std::uint64_t, bool> visiting;

    std::function<void(std::uint64_t, double)> dfs = [&](std::uint64_t node, double dist) {
        const auto it = best.find(node);
        if (it == best.end() or dist < it->second) best[node] = dist;

        visiting[node] = true;
        for (const auto &edge : graph.neighbors(node)) {
            if (visiting[edge.to]) continue;
            dfs(edge.to, dist + edgeTravelTime(edge));
        }
        visiting[node] = false;
    };

    dfs(source, 0.0);
    return best;
}

struct CorrectnessResult {
    int trials = 0;
    int failures = 0;
};

// Dijkstra vs. brute force on `trials` random small graphs. Returns pass/fail count.
CorrectnessResult runCorrectnessCheck(int trials, std::mt19937 &rng) {
    CorrectnessResult result;
    std::uniform_int_distribution<int> nodeCountDist(4, 9);

    for (auto t = 0; t < trials; ++t) {
        const auto nodeCount = nodeCountDist(rng);
        const auto graph = randomGraph(nodeCount, /*edgeCount=*/nodeCount * 2, rng);
        const std::uint64_t source = 1;

        const auto expected = bruteForceDistances(graph, source);

        Dijkstra solver(graph);
        solver.run(source);

        auto ok = true;
        for (auto id = 1; id <= nodeCount; ++id) {
            const auto exp = expected.find(id);
            const auto expectedReached = exp != expected.end();
            if (expectedReached != solver.reached(id)) {
                ok = false;
                break;
            }
            if (expectedReached and std::abs(exp->second - solver.distanceTo(id)) > kEpsilon) {
                ok = false;
                break;
            }
        }

        ++result.trials;
        if (!ok) {
            ++result.failures;
            std::cerr << "correctness FAILURE on trial " << t << " (nodeCount=" << nodeCount << ")\n";
        }
    }
    return result;
}

struct TimingStats {
    double meanMs = 0.0;
    double medianMs = 0.0;
    double p95Ms = 0.0;
};

// Times `runs` Dijkstra::run calls from random sources. Returns mean/median/p95 (ms).
TimingStats timeRuns(const Graph &graph, int runs, std::mt19937 &rng) {
    std::vector<std::uint64_t> ids;
    ids.reserve(graph.nodes().size());
    for (const auto &[id, node] : graph.nodes()) ids.push_back(id);
    std::uniform_int_distribution<std::size_t> pick(0, ids.size() - 1);

    Dijkstra solver(graph);
    std::vector<double> samplesMs;
    samplesMs.reserve(runs);

    for (auto i = 0; i < runs; ++i) {
        const auto source = ids[pick(rng)];
        const auto start = std::chrono::steady_clock::now();
        solver.run(source);
        const auto end = std::chrono::steady_clock::now();
        samplesMs.push_back(std::chrono::duration<double, std::milli>(end - start).count());
    }

    std::sort(samplesMs.begin(), samplesMs.end());
    TimingStats stats;
    stats.meanMs = std::accumulate(samplesMs.begin(), samplesMs.end(), 0.0) / samplesMs.size();
    stats.medianMs = samplesMs[samplesMs.size() / 2];
    stats.p95Ms = samplesMs[static_cast<std::size_t>(samplesMs.size() * 0.95)];
    return stats;
}

void printTimingHeader() {
    std::cout << std::left << std::setw(26) << "graph" << std::right << std::setw(10) << "nodes"
              << std::setw(10) << "edges" << std::setw(12) << "mean(ms)" << std::setw(12) << "median(ms)"
              << std::setw(12) << "p95(ms)" << "\n";
}

void printTimingRow(const std::string &label, std::size_t nodeCount, std::size_t edgeCount,
                     const TimingStats &stats) {
    std::cout << std::left << std::setw(26) << label << std::right << std::setw(10) << nodeCount
              << std::setw(10) << edgeCount << std::setw(12) << std::fixed << std::setprecision(3)
              << stats.meanMs << std::setw(12) << stats.medianMs << std::setw(12) << stats.p95Ms << "\n";
}

} // namespace

int main(int argc, char **argv) {
    std::mt19937 rng(42); // fixed seed for reproducibility

    std::cout << "=== Dijkstra correctness vs. brute force (small random graphs) ===\n";
    const auto correctness = runCorrectnessCheck(/*trials=*/200, rng);
    std::cout << (correctness.trials - correctness.failures) << "/" << correctness.trials
              << " trials matched brute force\n\n";

    std::cout << "=== Dijkstra timing ===\n";
    printTimingHeader();

    for (auto nodeCount : {1000, 10000, 100000}) {
        const auto graph = randomGraph(nodeCount, /*edgeCount=*/nodeCount * 3, rng);
        const auto stats = timeRuns(graph, /*runs=*/20, rng);
        printTimingRow("synthetic random", graph.nodeCount(), graph.edgeCount(), stats);
    }

    const std::string osmPath = argc > 1 ? argv[1] : "../../data/cluj-napoca.osm";
    std::ifstream probe(osmPath);
    if (probe.good()) {
        probe.close();
        const auto graph = ghostfleet::OsmGraphLoader::loadFromFile(osmPath);
        const auto stats = timeRuns(graph, /*runs=*/20, rng);
        printTimingRow("cluj-napoca (real OSM)", graph.nodeCount(), graph.edgeCount(), stats);
    } else {
        std::cout << "(skipping real OSM benchmark: '" << osmPath
                  << "' not found; pass a path as argv[1])\n";
    }

    return correctness.failures == 0 ? 0 : 1;
}

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

#include "graph.h"

namespace ghostfleet {

// Single-source shortest paths by travel time (seconds), computed from
// each edge's length_m and speed_kph. Construct once over a Graph, call
// run(source), then query distanceTo/reached/pathTo.
class Dijkstra {
public:
    explicit Dijkstra(const Graph &graph);

    // With a target, stops as soon as the target is settled — distanceTo/pathTo
    // for that target are exact, other nodes may be unexplored.
    void run(std::uint64_t source, std::optional<std::uint64_t> target = std::nullopt);

    double distanceTo(std::uint64_t node) const;
    bool reached(std::uint64_t node) const;
    std::vector<std::uint64_t> pathTo(std::uint64_t target) const;

    // Nodes expanded during the last run(), for benchmarking vs. AStar.
    std::size_t expandedCount() const { return Expanded; }

private:
    static double travelTime(const Edge &edge);

    const Graph &SourceGraph;
    std::uint64_t Source = 0;
    std::unordered_map<std::uint64_t, double> Distance;
    std::unordered_map<std::uint64_t, std::uint64_t> Parent;
    std::size_t Expanded = 0;
};

} // namespace ghostfleet

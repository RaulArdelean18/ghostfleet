#pragma once

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

#include "graph.h"

namespace ghostfleet {

// Point-to-point shortest travel time (seconds) via A* with a straight-line
// heuristic. Construct once over a Graph, call run(source, target), then
// query distance/reached/path.
class AStar {
public:
    explicit AStar(const Graph &graph);

    void run(std::uint64_t source, std::uint64_t target);

    double distance() const;
    bool reached() const;
    std::vector<std::uint64_t> path() const;

    // Nodes expanded during the last run(), for benchmarking vs. Dijkstra.
    std::size_t expandedCount() const { return Expanded; }

private:
    static double travelTime(const Edge &edge);
    static double haversineMeters(double lat1, double lon1, double lat2, double lon2);
    double heuristic(std::uint64_t from, std::uint64_t to) const;

    const Graph &SourceGraph;
    double MaxSpeedKph = 0.0;
    std::uint64_t Source = 0;
    std::uint64_t Target = 0;
    bool Reached = false;
    double TargetDistance = 0.0;
    std::unordered_map<std::uint64_t, double> Distance;
    std::unordered_map<std::uint64_t, std::uint64_t> Parent;
    std::size_t Expanded = 0;
};

} // namespace ghostfleet

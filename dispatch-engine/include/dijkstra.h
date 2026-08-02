#pragma once

#include <cstdint>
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

    void run(std::uint64_t source);

    double distanceTo(std::uint64_t node) const;
    bool reached(std::uint64_t node) const;
    std::vector<std::uint64_t> pathTo(std::uint64_t target) const;

private:
    static double travelTime(const Edge &edge);

    const Graph &SourceGraph;
    std::uint64_t Source = 0;
    std::unordered_map<std::uint64_t, double> Distance;
    std::unordered_map<std::uint64_t, std::uint64_t> Parent;
};

} // namespace ghostfleet

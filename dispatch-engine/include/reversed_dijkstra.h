#pragma once

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "graph.h"

namespace ghostfleet {

// Shortest travel time to a fixed client node from every other node,
// computed by running Dijkstra from the client over the reversed graph.
// Construct once over a Graph, call run(client, candidates, k), then query
// distanceTo/reached/settledCandidates.
class ReversedDijkstra {
public:
    explicit ReversedDijkstra(const Graph &graph);

    void run(std::uint64_t client, const std::unordered_set<std::uint64_t> &candidates,
             std::size_t k);

    double distanceTo(std::uint64_t node) const;
    bool reached(std::uint64_t node) const;
    const std::vector<std::pair<std::uint64_t, double>> &settledCandidates() const;

private:
    static double travelTime(const Edge &edge);
    void buildReverseAdjacency();

    const Graph &SourceGraph;
    std::unordered_map<std::uint64_t, std::vector<Edge>> ReverseAdjacency;
    std::unordered_map<std::uint64_t, double> Distance;
    std::vector<std::pair<std::uint64_t, double>> SettledCandidates;
};

} // namespace ghostfleet

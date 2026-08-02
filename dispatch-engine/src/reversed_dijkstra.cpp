#include "reversed_dijkstra.h"

#include <limits>
#include <queue>

namespace ghostfleet {

double ReversedDijkstra::travelTime(const Edge &edge) {
    if (edge.speed_kph <= 0.0) return std::numeric_limits<double>::infinity();
    const auto speed_mps = edge.speed_kph * 1000.0 / 3600.0;
    return edge.length_m / speed_mps;
}

ReversedDijkstra::ReversedDijkstra(const Graph &graph) : SourceGraph(graph) {
    buildReverseAdjacency();
}

void ReversedDijkstra::buildReverseAdjacency() {
    for (const auto &[id, node] : SourceGraph.nodes()) {
        ReverseAdjacency.try_emplace(id);
    }
    for (const auto &[from, node] : SourceGraph.nodes()) {
        for (const auto &edge : SourceGraph.neighbors(from)) {
            ReverseAdjacency[edge.to].push_back(
                Edge{from, edge.length_m, edge.speed_kph, edge.osm_way_id});
        }
    }
}

void ReversedDijkstra::run(std::uint64_t client, const std::unordered_set<std::uint64_t> &candidates,
                            std::size_t k) {
    Distance.clear();
    SettledCandidates.clear();

    if (!SourceGraph.hasNode(client) or k == 0) return;

    using pii = std::pair<double, std::uint64_t>; // (distance, node)
    std::priority_queue<pii, std::vector<pii>, std::greater<>> pq;

    Distance[client] = 0.0;
    pq.emplace(0.0, client);

    while (!pq.empty() and SettledCandidates.size() < k) {
        const auto [dist, node] = pq.top();
        pq.pop();

        const auto settled = Distance.find(node);
        if (settled != Distance.end() and dist > settled->second) continue;

        if (candidates.count(node) != 0) {
            SettledCandidates.emplace_back(node, dist);
        }

        const auto reverseEdges = ReverseAdjacency.find(node);
        if (reverseEdges == ReverseAdjacency.end()) continue;

        for (const auto &edge : reverseEdges->second) {
            const auto newDist = dist + travelTime(edge);
            const auto existing = Distance.find(edge.to);
            if (existing == Distance.end() or newDist < existing->second) {
                Distance[edge.to] = newDist;
                pq.emplace(newDist, edge.to);
            }
        }
    }
}

double ReversedDijkstra::distanceTo(std::uint64_t node) const {
    const auto it = Distance.find(node);
    return it != Distance.end() ? it->second : std::numeric_limits<double>::infinity();
}

bool ReversedDijkstra::reached(std::uint64_t node) const {
    return Distance.find(node) != Distance.end();
}

const std::vector<std::pair<std::uint64_t, double>> &ReversedDijkstra::settledCandidates() const {
    return SettledCandidates;
}

} // namespace ghostfleet

#include "dijkstra.h"

#include <algorithm>
#include <limits>
#include <queue>
#include <utility>

namespace ghostfleet {

double Dijkstra::travelTime(const Edge &edge) {
    if (edge.speed_kph <= 0.0) return std::numeric_limits<double>::infinity();
    const double speed_mps = edge.speed_kph * 1000.0 / 3600.0;
    return edge.length_m / speed_mps;
}

Dijkstra::Dijkstra(const Graph &graph) : SourceGraph(graph) {}

void Dijkstra::run(std::uint64_t source, std::optional<std::uint64_t> target) {
    Distance.clear();
    Parent.clear();
    Source = source;
    Expanded = 0;

    if (!SourceGraph.hasNode(source)) return;

    using pii = std::pair<double, std::uint64_t>; // (distance, node)
    std::priority_queue<pii, std::vector<pii>, std::greater<>> pq;

    Distance[source] = 0.0;
    pq.emplace(0.0, source);

    while (!pq.empty()) {
        const auto [dist, node] = pq.top();
        pq.pop();

        const auto settled = Distance.find(node);
        if (settled != Distance.end() and dist > settled->second) continue;

        ++Expanded;

        if (target.has_value() and node == *target) return;

        for (auto &edge : SourceGraph.neighbors(node)) {
            const double newDist = dist + travelTime(edge);
            const auto existing = Distance.find(edge.to);
            if (existing == Distance.end() or newDist < existing->second) {
                Distance[edge.to] = newDist;
                Parent[edge.to] = node;
                pq.emplace(newDist, edge.to);
            }
        }
    }
}

double Dijkstra::distanceTo(std::uint64_t node) const {
    const auto it = Distance.find(node);
    return it != Distance.end() ? it->second : std::numeric_limits<double>::infinity();
}

bool Dijkstra::reached(std::uint64_t node) const {
    return Distance.find(node) != Distance.end();
}

std::vector<std::uint64_t> Dijkstra::pathTo(std::uint64_t target) const {
    if (!reached(target)) return {};

    std::vector<std::uint64_t> path;
    std::uint64_t current = target;
    path.push_back(current);
    while (current != Source) {
        const auto parent = Parent.find(current);
        if (parent == Parent.end()) return {};
        current = parent->second;
        path.push_back(current);
    }

    std::reverse(path.begin(), path.end());
    return path;
}

} // namespace ghostfleet

#include "min_cost_flow.h"

#include <algorithm>
#include <limits>
#include <queue>
#include <utility>

namespace ghostfleet {

namespace {
constexpr double kInfinity = std::numeric_limits<double>::infinity();
constexpr std::size_t kNoEdge = std::numeric_limits<std::size_t>::max();
} // namespace

MinCostFlow::MinCostFlow(std::size_t numNodes)
    : NumNodes(numNodes), Adjacency(numNodes), Potential(numNodes, 0.0) {}

MinCostFlow::EdgeHandle MinCostFlow::addEdge(std::size_t from, std::size_t to,
                                             double capacity, double cost) {
    const std::size_t forwardIndex = Adjacency[from].size();
    const std::size_t reverseIndex = Adjacency[to].size();

    Adjacency[from].push_back(Edge{to, capacity, cost, reverseIndex});
    Adjacency[to].push_back(Edge{from, 0.0, -cost, forwardIndex});

    return EdgeHandle{from, forwardIndex};
}

double MinCostFlow::flowOn(EdgeHandle handle) const {
    const Edge &forward = Adjacency[handle.from][handle.index];
    return Adjacency[forward.to][forward.reverse].capacity;
}

bool MinCostFlow::dijkstra(std::size_t source, std::size_t sink) {
    Distance.assign(NumNodes, kInfinity);
    PrevNode.assign(NumNodes, kNoEdge);
    PrevEdge.assign(NumNodes, kNoEdge);
    std::vector<bool> settled(NumNodes, false);

    using pdi = std::pair<double, std::size_t>; // (reduced distance, node)
    std::priority_queue<pdi, std::vector<pdi>, std::greater<>> pq;

    Distance[source] = 0.0;
    pq.emplace(0.0, source);

    while (!pq.empty()) {
        const auto [dist, node] = pq.top();
        pq.pop();

        if (settled[node])
            continue;
        settled[node] = true;

        for (std::size_t i = 0; i < Adjacency[node].size(); ++i) {
            const Edge &edge = Adjacency[node][i];
            // Skipping settled targets keeps the PrevNode chain acyclic even when
            // float cancellation in the potentials yields an epsilon-negative
            // reduced cost; re-relaxing a settled node can otherwise point it at
            // its own descendant and the augmenting-path walk loops forever.
            if (edge.capacity <= 0.0 or settled[edge.to])
                continue;

            // reduced cost; clamped because it's only epsilon-negative via float error
            const double reduced = std::max(
                0.0, edge.cost + Potential[node] - Potential[edge.to]);
            const double newDist = dist + reduced;
            if (newDist < Distance[edge.to]) {
                Distance[edge.to] = newDist;
                PrevNode[edge.to] = node;
                PrevEdge[edge.to] = i;
                pq.emplace(newDist, edge.to);
            }
        }
    }

    return Distance[sink] < kInfinity;
}

MinCostFlow::Result MinCostFlow::run(std::size_t source, std::size_t sink) {
    Result result;

    while (dijkstra(source, sink)) {
        for (std::size_t node = 0; node < NumNodes; ++node) {
            if (Distance[node] < kInfinity)
                Potential[node] += Distance[node];
        }

        double bottleneck = kInfinity;
        for (std::size_t node = sink; node != source; node = PrevNode[node]) {
            const Edge &edge = Adjacency[PrevNode[node]][PrevEdge[node]];
            bottleneck = std::min(bottleneck, edge.capacity);
        }

        double pathCost = 0.0;
        for (std::size_t node = sink; node != source; node = PrevNode[node]) {
            Edge &forward = Adjacency[PrevNode[node]][PrevEdge[node]];
            pathCost += forward.cost;
            forward.capacity -= bottleneck;
            Adjacency[forward.to][forward.reverse].capacity += bottleneck;
        }

        result.flow += bottleneck;
        result.cost += bottleneck * pathCost;
    }

    return result;
}

} // namespace ghostfleet

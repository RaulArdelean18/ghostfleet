#include "landmarks.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_set>

#include "dijkstra.h"
#include "reversed_dijkstra.h"

namespace ghostfleet {

// Wraps the graph the landmarks will be selected and measured over.
Landmarks::Landmarks(const Graph &graph) : SourceGraph(graph) {}

// Picks up to `count` landmarks and precomputes their distance tables.
void Landmarks::select(std::size_t count) {
    LandmarkIds.clear();
    ForwardDistance.clear();
    BackwardDistance.clear();

    if (count == 0 or SourceGraph.nodes().empty()) return;

    std::unordered_set<std::uint64_t> allNodes;
    allNodes.reserve(SourceGraph.nodeCount());
    for (const auto &[id, node] : SourceGraph.nodes()) allNodes.insert(id);

    // Running min travel time from any landmark picked so far to each node,
    // used to greedily pick the next (farthest reachable, unpicked) landmark.
    std::unordered_map<std::uint64_t, double> minDistanceToLandmarks;
    minDistanceToLandmarks.reserve(SourceGraph.nodeCount());
    for (const auto &id : allNodes) {
        minDistanceToLandmarks[id] = std::numeric_limits<double>::infinity();
    }

    Dijkstra forward(SourceGraph);
    ReversedDijkstra backward(SourceGraph);
    std::unordered_set<std::uint64_t> picked;

    // Seed deterministically off the first node, so preprocessing is
    // reproducible across runs for the same graph.
    std::uint64_t next = SourceGraph.nodes().begin()->first;

    while (LandmarkIds.size() < count) {
        forward.run(next);
        backward.run(next, allNodes, allNodes.size());

        std::unordered_map<std::uint64_t, double> forwardDist;
        std::unordered_map<std::uint64_t, double> backwardDist;
        forwardDist.reserve(allNodes.size());
        backwardDist.reserve(allNodes.size());
        for (const auto &id : allNodes) {
            if (forward.reached(id)) forwardDist[id] = forward.distanceTo(id);
            if (backward.reached(id)) backwardDist[id] = backward.distanceTo(id);
        }

        LandmarkIds.push_back(next);
        picked.insert(next);
        ForwardDistance.push_back(std::move(forwardDist));
        BackwardDistance.push_back(std::move(backwardDist));

        if (LandmarkIds.size() == count) break;

        double best = -1.0;
        std::uint64_t bestNode = next;
        bool found = false;
        for (const auto &[id, dist] : ForwardDistance.back()) {
            auto &running = minDistanceToLandmarks[id];
            running = std::min(running, dist);
            if (picked.count(id) != 0 or !std::isfinite(running)) continue;
            if (running > best) {
                best = running;
                bestNode = id;
                found = true;
            }
        }
        if (!found) break; // no more reachable, unpicked nodes left
        next = bestNode;
    }
}

// Shortest travel time (seconds) from landmark `landmarkIndex` to `node`.
double Landmarks::distanceFrom(std::size_t landmarkIndex, std::uint64_t node) const {
    const auto &dist = ForwardDistance.at(landmarkIndex);
    const auto it = dist.find(node);
    return it != dist.end() ? it->second : std::numeric_limits<double>::infinity();
}

// Shortest travel time (seconds) from `node` to landmark `landmarkIndex`.
double Landmarks::distanceTo(std::size_t landmarkIndex, std::uint64_t node) const {
    const auto &dist = BackwardDistance.at(landmarkIndex);
    const auto it = dist.find(node);
    return it != dist.end() ? it->second : std::numeric_limits<double>::infinity();
}

} // namespace ghostfleet

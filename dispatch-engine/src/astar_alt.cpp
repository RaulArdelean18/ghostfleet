#include "astar_alt.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <queue>
#include <tuple>

namespace ghostfleet {

double AStarALT::travelTime(const Edge &edge) {
    if (edge.speed_kph <= 0.0) return std::numeric_limits<double>::infinity();
    const double speed_mps = edge.speed_kph * 1000.0 / 3600.0;
    return edge.length_m / speed_mps;
}

AStarALT::AStarALT(const Graph &graph, const Landmarks &landmarks)
    : SourceGraph(graph), LandmarksTable(landmarks) {}

// Triangle inequality against each landmark L: d(node,target) is at least
// d(L,target)-d(L,node), and at least d(node,L)-d(target,L).
double AStarALT::heuristic(std::uint64_t node) const {
    double best = 0.0;
    for (std::size_t i = 0; i < LandmarksTable.landmarkCount(); ++i) {
        const double toTarget = LandmarkToTarget[i];
        const double fromTarget = LandmarkFromTarget[i];
        const double toNode = LandmarksTable.distanceFrom(i, node);
        const double fromNode = LandmarksTable.distanceTo(i, node);

        if (std::isfinite(toTarget) and std::isfinite(toNode)) {
            best = std::max(best, toTarget - toNode);
        }
        if (std::isfinite(fromNode) and std::isfinite(fromTarget)) {
            best = std::max(best, fromNode - fromTarget);
        }
    }
    return best;
}

void AStarALT::run(std::uint64_t source, std::uint64_t target) {
    Distance.clear();
    Parent.clear();
    Source = source;
    Target = target;
    Reached = false;
    TargetDistance = std::numeric_limits<double>::infinity();
    Expanded = 0;

    if (!SourceGraph.hasNode(source) or !SourceGraph.hasNode(target)) return;

    const auto landmarkCount = LandmarksTable.landmarkCount();
    LandmarkToTarget.resize(landmarkCount);
    LandmarkFromTarget.resize(landmarkCount);
    for (std::size_t i = 0; i < landmarkCount; ++i) {
        LandmarkToTarget[i] = LandmarksTable.distanceFrom(i, target);
        LandmarkFromTarget[i] = LandmarksTable.distanceTo(i, target);
    }

    // (f, g, node); g is carried alongside to detect stale entries.
    using tpl = std::tuple<double, double, std::uint64_t>;
    std::priority_queue<tpl, std::vector<tpl>, std::greater<>> open;

    Distance[source] = 0.0;
    open.emplace(heuristic(source), 0.0, source);

    while (!open.empty()) {
        const auto [f, g, node] = open.top();
        open.pop();

        const auto settled = Distance.find(node);
        if (settled != Distance.end() and g > settled->second) continue;

        if (node == target) {
            Reached = true;
            TargetDistance = g;
            break;
        }

        ++Expanded;

        for (const auto &edge : SourceGraph.neighbors(node)) {
            const double newDist = g + travelTime(edge);
            const auto existing = Distance.find(edge.to);
            if (existing == Distance.end() or newDist < existing->second) {
                Distance[edge.to] = newDist;
                Parent[edge.to] = node;
                open.emplace(newDist + heuristic(edge.to), newDist, edge.to);
            }
        }
    }
}

double AStarALT::distance() const { return TargetDistance; }

bool AStarALT::reached() const { return Reached; }

std::vector<std::uint64_t> AStarALT::path() const {
    if (!Reached) return {};

    std::vector<std::uint64_t> result;
    std::uint64_t current = Target;
    result.push_back(current);
    while (current != Source) {
        const auto parent = Parent.find(current);
        if (parent == Parent.end()) return {};
        current = parent->second;
        result.push_back(current);
    }

    std::reverse(result.begin(), result.end());
    return result;
}

} // namespace ghostfleet

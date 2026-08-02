#pragma once

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

#include "graph.h"

namespace ghostfleet {

// Landmark preprocessing for ALT (A*, Landmarks, Triangle inequality).
// Picks a set of landmark nodes and precomputes shortest travel times
// between each landmark and every other node, for the ALT heuristic
// (wired into A* separately) to use as a lower bound.
class Landmarks {
public:
    explicit Landmarks(const Graph &graph);

    // Picks up to `count` landmarks and precomputes their distance tables.
    void select(std::size_t count);

    // Number of landmarks actually picked (may be less than requested).
    std::size_t landmarkCount() const { return LandmarkIds.size(); }
    // The picked landmark node ids.
    const std::vector<std::uint64_t> &landmarkIds() const { return LandmarkIds; }

    // Shortest travel time (seconds) from landmark `landmarkIndex` to `node`.
    double distanceFrom(std::size_t landmarkIndex, std::uint64_t node) const;
    // Shortest travel time (seconds) from `node` to landmark `landmarkIndex`.
    double distanceTo(std::size_t landmarkIndex, std::uint64_t node) const;

private:
    const Graph &SourceGraph;
    std::vector<std::uint64_t> LandmarkIds;
    // Per landmark, indexed the same as LandmarkIds.
    std::vector<std::unordered_map<std::uint64_t, double>> ForwardDistance;
    std::vector<std::unordered_map<std::uint64_t, double>> BackwardDistance;
};

} // namespace ghostfleet

#pragma once

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

#include "graph.h"
#include "landmarks.h"

namespace ghostfleet {

// Point-to-point shortest travel time (seconds) via A* with the ALT
// (A*, Landmarks, Triangle inequality) heuristic, in place of AStar's
// straight-line one. Same interface as AStar otherwise.
class AStarALT {
public:
    AStarALT(const Graph &graph, const Landmarks &landmarks);

    void run(std::uint64_t source, std::uint64_t target);

    double distance() const;
    bool reached() const;
    std::vector<std::uint64_t> path() const;

    std::size_t expandedCount() const { return Expanded; }

private:
    static double travelTime(const Edge &edge);
    double heuristic(std::uint64_t node) const;

    const Graph &SourceGraph;
    const Landmarks &LandmarksTable;
    std::uint64_t Source = 0;
    std::uint64_t Target = 0;
    bool Reached = false;
    double TargetDistance = 0.0;
    std::unordered_map<std::uint64_t, double> Distance;
    std::unordered_map<std::uint64_t, std::uint64_t> Parent;
    std::size_t Expanded = 0;

    // Per-landmark distances to/from Target, refreshed each run().
    std::vector<double> LandmarkToTarget;
    std::vector<double> LandmarkFromTarget;
};

} // namespace ghostfleet

#pragma once

#include <cstddef>
#include <vector>

namespace ghostfleet {

// Sparse min-cost max-flow solver (successive shortest paths, Dijkstra +
// Johnson potentials). Operates on a small flow network with nodes
// numbered [0, numNodes), not the road Graph. Requires non-negative
// edge costs.
class MinCostFlow {
  public:
    explicit MinCostFlow(std::size_t numNodes);

    struct EdgeHandle {
        std::size_t from = 0;
        std::size_t index = 0;
    };

    // Adds a directed edge; returns a handle for reading back its flow.
    EdgeHandle addEdge(std::size_t from, std::size_t to, double capacity,
                       double cost);

    struct Result {
        double flow = 0.0;
        double cost = 0.0;
    };

    // Total flow and cost of the min-cost max-flow from source to sink.
    Result run(std::size_t source, std::size_t sink);

    // Flow currently routed through the given edge.
    double flowOn(EdgeHandle handle) const;

  private:
    struct Edge {
        std::size_t to;
        double capacity;
        double cost;
        std::size_t reverse; // residual edge index
    };

    // True if sink is reachable from source.
    bool dijkstra(std::size_t source, std::size_t sink);

    std::size_t NumNodes;
    std::vector<std::vector<Edge>> Adjacency;
    std::vector<double> Potential;
    std::vector<double> Distance;
    std::vector<std::size_t> PrevNode;
    std::vector<std::size_t> PrevEdge;
};

} // namespace ghostfleet

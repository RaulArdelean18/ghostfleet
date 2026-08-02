#pragma once

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace ghostfleet {

struct Node {
    std::uint64_t id = 0;
    double lat = 0.0;
    double lon = 0.0;
};

struct Edge {
    std::uint64_t to = 0;
    double length_m = 0.0;
    double speed_kph = 0.0;
    std::uint64_t osm_way_id = 0;
};

// Directed adjacency-list road graph. Vertices are road intersections
// (and dead ends); OSM shape points along a way are not vertices here,
// they're folded into the length of the edge that spans between the
// intersections on either side of them. See osm_graph_loader.h.
class Graph {
public:
    void addNode(std::uint64_t id, double lat, double lon);
    void addEdge(std::uint64_t from, std::uint64_t to, double length_m,
                 double speed_kph, std::uint64_t osm_way_id);

    bool hasNode(std::uint64_t id) const;
    const Node &node(std::uint64_t id) const;
    const std::vector<Edge> &neighbors(std::uint64_t id) const;

    std::size_t nodeCount() const { return Nodes.size(); }
    std::size_t edgeCount() const { return Edge_count; }

    const std::unordered_map<std::uint64_t, Node> &nodes() const { return Nodes; }

private:
    std::unordered_map<std::uint64_t, Node> Nodes;
    std::unordered_map<std::uint64_t, std::vector<Edge>> Adjacency;
    std::size_t Edge_count = 0;
};

} // namespace ghostfleet

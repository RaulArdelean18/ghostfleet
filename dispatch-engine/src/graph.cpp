#include "graph.h"

#include <stdexcept>

namespace ghostfleet {

void Graph::addNode(std::uint64_t id, double lat, double lon) {
    Nodes[id] = Node{id, lat, lon};
    Adjacency.try_emplace(id);
}

void Graph::addEdge(std::uint64_t from, std::uint64_t to, double length_m,
                     double speed_kph, std::uint64_t osm_way_id) {
    Adjacency[from].push_back(Edge{to, length_m, speed_kph, osm_way_id});
    ++Edge_count;
}

bool Graph::hasNode(std::uint64_t id) const {
    return Nodes.find(id) != Nodes.end();
}

const Node &Graph::node(std::uint64_t id) const {
    auto it = Nodes.find(id);
    if (it == Nodes.end()) {
        throw std::out_of_range("Graph::node: no such node id");
    }
    return it->second;
}

const std::vector<Edge> &Graph::neighbors(std::uint64_t id) const {
    auto it = Adjacency.find(id);
    if (it == Adjacency.end()) {
        throw std::out_of_range("Graph::neighbors: no such node id");
    }
    return it->second;
}

} // namespace ghostfleet

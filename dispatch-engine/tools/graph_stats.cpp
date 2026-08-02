// Manual verification tool: loads an OSM extract and prints basic graph
// stats, so loader changes can be sanity-checked against real data without
// wiring up the full dispatch engine. Not part of the automated test suite.
#include "graph.h"
#include "osm_graph_loader.h"

#include <iostream>

int main(int argc, char **argv) {
    if (argc != 2) {
        std::cerr << "usage: graph_stats <path-to-osm-extract>\n";
        return 1;
    }

    const ghostfleet::Graph graph = ghostfleet::OsmGraphLoader::loadFromFile(argv[1]);

    std::size_t isolated = 0;
    std::size_t total_degree = 0;
    for (const auto &[id, node] : graph.nodes()) {
        const std::size_t degree = graph.neighbors(id).size();
        total_degree += degree;
        if (degree == 0) ++isolated;
    }

    std::cout << "nodes:            " << graph.nodeCount() << "\n";
    std::cout << "directed edges:   " << graph.edgeCount() << "\n";
    std::cout << "avg out-degree:   "
              << (graph.nodeCount() ? static_cast<double>(total_degree) / graph.nodeCount() : 0.0)
              << "\n";
    std::cout << "isolated nodes:   " << isolated << "\n";
    return 0;
}

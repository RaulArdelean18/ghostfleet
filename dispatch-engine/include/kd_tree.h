#pragma once

#include <cstddef>
#include <cstdint>
#include <queue>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ghostfleet {

// Static k-d tree, same k-NN interface as GridIndex; rebuilds on every insert/remove.
class KdTree {
  public:
    struct Neighbor {
        std::uint64_t id;
        double distance_m;
    };

    KdTree() = default;

    void insert(std::uint64_t id, double lat, double lon); // upsert
    void remove(std::uint64_t id);

    std::vector<Neighbor> kNearest(double lat, double lon, std::size_t k) const; // ascending by distance

    std::size_t size() const { return Positions.size(); }
    bool contains(std::uint64_t id) const {
        return Positions.find(id) != Positions.end();
    }

  private:
    struct Node {
        std::uint64_t id = 0;
        double x = 0.0;
        double y = 0.0;
        int left = -1;
        int right = -1;
    };
    using DistId = std::pair<double, std::uint64_t>; // (distance_m, id)

    std::pair<double, double> project(double lat, double lon) const;
    void rebuild();
    static int build(std::vector<Node> &nodes, int lo, int hi, int depth); // median-partition, returns subtree root index
    void visit(int node, int depth, double qx, double qy, std::size_t k,
               std::priority_queue<DistId> &heap) const;

    std::unordered_map<std::uint64_t, std::pair<double, double>>
        Positions; // id -> (lat, lon)
    std::vector<Node> Nodes; // index-linked tree storage, rebuilt in place
    int Root = -1;
};

} // namespace ghostfleet

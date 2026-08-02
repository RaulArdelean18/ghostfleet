#include "kd_tree.h"

#include <algorithm>
#include <cmath>

namespace ghostfleet {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr double kMetersPerDegLat = 111320.0;
constexpr double kReferenceLatDeg = 46.7712; // Cluj-Napoca; matches GridIndex's projection
} // namespace

std::pair<double, double> KdTree::project(double lat, double lon) const {
    const double metersPerDegLon =
        kMetersPerDegLat * std::cos(kReferenceLatDeg * kPi / 180.0);
    return {lon * metersPerDegLon, lat * kMetersPerDegLat};
}

void KdTree::insert(std::uint64_t id, double lat, double lon) {
    Positions[id] = {lat, lon};
    rebuild();
}

void KdTree::remove(std::uint64_t id) {
    if (Positions.erase(id) > 0)
        rebuild();
}

int KdTree::build(std::vector<Node> &nodes, int lo, int hi, int depth) {
    if (lo >= hi)
        return -1;

    const int mid = lo + (hi - lo) / 2;
    const bool axisX = (depth % 2 == 0);
    std::nth_element(nodes.begin() + lo, nodes.begin() + mid, nodes.begin() + hi,
                      [axisX](const Node &a, const Node &b) {
                          return axisX ? a.x < b.x : a.y < b.y;
                      });

    nodes[mid].left = build(nodes, lo, mid, depth + 1);
    nodes[mid].right = build(nodes, mid + 1, hi, depth + 1);
    return mid;
}

void KdTree::rebuild() {
    std::vector<Node> nodes;
    nodes.reserve(Positions.size());
    for (const auto &[id, latLon] : Positions) {
        const auto [x, y] = project(latLon.first, latLon.second);
        nodes.push_back(Node{id, x, y, -1, -1});
    }

    Root = build(nodes, 0, static_cast<int>(nodes.size()), 0);
    Nodes = std::move(nodes);
}

void KdTree::visit(int node, int depth, double qx, double qy, std::size_t k,
                    std::priority_queue<DistId> &heap) const {
    if (node == -1)
        return;

    const Node &n = Nodes[node];
    const double dist = std::hypot(n.x - qx, n.y - qy);
    if (heap.size() < k) {
        heap.emplace(dist, n.id);
    } else if (dist < heap.top().first) {
        heap.pop();
        heap.emplace(dist, n.id);
    }

    const bool axisX = (depth % 2 == 0);
    const double diff = axisX ? (qx - n.x) : (qy - n.y);
    const int near = diff < 0 ? n.left : n.right;
    const int far = diff < 0 ? n.right : n.left;

    visit(near, depth + 1, qx, qy, k, heap);
    if (heap.size() < k or std::abs(diff) < heap.top().first) // splitting plane closer than k-th best?
        visit(far, depth + 1, qx, qy, k, heap);
}

std::vector<KdTree::Neighbor> KdTree::kNearest(double lat, double lon,
                                               std::size_t k) const {
    std::vector<Neighbor> result;
    if (k == 0 or Root == -1)
        return result;

    const auto [qx, qy] = project(lat, lon);
    std::priority_queue<DistId> heap; // max-heap, bounded to size k
    visit(Root, 0, qx, qy, k, heap);

    result.reserve(heap.size());
    while (!heap.empty()) {
        result.push_back(Neighbor{heap.top().second, heap.top().first});
        heap.pop();
    }
    std::reverse(result.begin(), result.end()); // heap pops largest-first
    return result;
}

} // namespace ghostfleet

#pragma once

#include <istream>
#include <string>

#include "graph.h"

namespace ghostfleet {

// Builds a routing Graph from an OSM XML extract (as produced by
// scripts/fetch_osm_extract.sh). Only `way`s carrying a highway tag
// usable for vehicle routing are considered; footways, paths, steps,
// etc. are skipped. `oneway` and `maxspeed` tags are honored, with
// speed defaults keyed off highway class when maxspeed is absent.
class OsmGraphLoader {
public:
    static Graph loadFromFile(const std::string &path);
    static Graph loadFromStream(std::istream &input);
};

} // namespace ghostfleet

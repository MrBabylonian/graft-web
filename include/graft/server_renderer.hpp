#pragma once

#include <string>

#include "graft/node.hpp"

namespace graft {

// Renders the tree to HTML with no host document. Components run
// their render bodies (hooks included) but not their effects, event
// handlers are dropped, and portals render nothing. Adjacent text
// nodes are separated by an empty comment so an HTML parser keeps
// them apart, which lets a client hydrate the markup node for node.
std::string render_to_string(const Node& node);

}  // namespace graft

#pragma once

#include <utility>
#include <vector>

#include "graft/node.hpp"

namespace graft::test {

inline Node fragment_of(std::vector<Node> children) {
  return Node{FragmentNode{.children = std::move(children)}};
}

}  // namespace graft::test

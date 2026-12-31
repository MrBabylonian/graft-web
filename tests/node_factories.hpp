#pragma once

#include <utility>
#include <vector>

#include "graft/builder.hpp"
#include "graft/node.hpp"

namespace graft::test {

inline Node fragment_of(std::vector<Node> children) {
  return graft::fragment(std::move(children));
}

}  // namespace graft::test

#pragma once

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>

#include "fake_dom.hpp"
#include "graft/reconciler.hpp"
#include "graft/server_renderer.hpp"
#include "markup_loader.hpp"

namespace graft::test {

// A host holding the server render of a tree, parsed, with a reconciler
// ready to hydrate it.
struct ServerPage {
  explicit ServerPage(const Node& server_tree) : reconciler(dom) {
    host = *dom.create_element("main", std::nullopt);
    EXPECT_TRUE(load_markup(dom, host, render_to_string(server_tree)));
    nodes_before = dom.node_count();
    html_before = dom.describe(host);
  }

  // The nth child of the host, by id.
  DomNodeId child_at(std::size_t index) const { return dom.find_node(host)->child_ids.at(index); }

  bool host_holds(DomNodeId node) const {
    const auto& child_ids = dom.find_node(host)->child_ids;
    return std::find(child_ids.begin(), child_ids.end(), node) != child_ids.end();
  }

  FakeDom dom;
  DomNodeId host;
  Reconciler reconciler;
  std::size_t nodes_before{0};
  std::string html_before;
};

}  // namespace graft::test

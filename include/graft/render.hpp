#pragma once

#include <expected>
#include <memory>

#include "graft/reconciler.hpp"
#include "graft/dom.hpp"
#include "graft/error.hpp"
#include "graft/node.hpp"

namespace graft {

// The root entry point: realizes the node tree under parent and
// returns a handle whose update method re-reconciles the same
// position with a new tree.
class RenderRoot {
 public:
  static std::expected<RenderRoot, DomError> create(Dom& dom, Node node, DomNodeId parent);

  // Like create, but adopts the parent's existing children, which
  // hold the server render of the same tree, instead of building
  // new dom nodes.
  static std::expected<RenderRoot, DomError> hydrate(Dom& dom, Node node, DomNodeId parent);

  std::expected<DomNodeId, DomError> update(Node next_node);

  std::expected<void, DomError> remove();

 private:
  explicit RenderRoot(std::unique_ptr<Reconciler> reconciler) : reconciler_{std::move(reconciler)} {}

  std::unique_ptr<Reconciler> reconciler_;
};

}  // namespace graft
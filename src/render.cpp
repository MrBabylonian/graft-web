#include "graft/render.hpp"

#include <utility>

namespace graft {

std::expected<RenderRoot, DomError> RenderRoot::create(Dom& dom, Node node, DomNodeId parent) {
  auto reconciler = std::make_unique<Reconciler>(dom);
  auto mount_result = reconciler->mount(std::move(node), parent);
  if (!mount_result.has_value()) {
    return std::unexpected{mount_result.error()};
  }
  return RenderRoot{std::move(reconciler)};
}

std::expected<RenderRoot, DomError> RenderRoot::hydrate(Dom& dom, Node node, DomNodeId parent) {
  auto reconciler = std::make_unique<Reconciler>(dom);
  auto hydrate_result = reconciler->hydrate(std::move(node), parent);
  if (!hydrate_result.has_value()) {
    return std::unexpected{hydrate_result.error()};
  }
  return RenderRoot{std::move(reconciler)};
}

std::expected<DomNodeId, DomError> RenderRoot::update(Node next_node) {
  return reconciler_->update(std::move(next_node));
}

std::expected<void, DomError> RenderRoot::remove() {
  return reconciler_->remove();
}

}  // namespace graft
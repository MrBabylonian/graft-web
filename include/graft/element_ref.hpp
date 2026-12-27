#pragma once

#include <memory>
#include <optional>

#include "graft/dom.hpp"

namespace graft {

// A shared handle to the host node a component's subtree
// currently occupies, or to nothing before the first attach.
// The reconciler sets it when the element mounts and clears it
// on removal; component code reads it at any time. Copies share
// one slot, and equality compares the slot, not the node in it.
class ElementRef {
 public:
  ElementRef() = default;
  // No move operations: a moved-from handle would have no slot.
  ElementRef(const ElementRef&) = default;
  ElementRef& operator=(const ElementRef&) = default;

  [[nodiscard]] std::optional<DomNodeId> get() const { return *node_id_; }

  // Installs the attached host node, or clears it when the
  // element is detached. Called by the reconciler, not by
  // component code.
  void set(std::optional<DomNodeId> node_id) const { *node_id_ = node_id; }

  bool operator==(const ElementRef&) const = default;

 private:
  std::shared_ptr<std::optional<DomNodeId>> node_id_{
      std::make_shared<std::optional<DomNodeId>>()};
};

}  // namespace graft
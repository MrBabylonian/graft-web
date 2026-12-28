#include "graft/realized_tree.hpp"

#include <algorithm>

namespace graft {

bool owns_dom_node(const RealizedNode& realized) {
  return realized.kind == RealizedKind::Text || realized.kind == RealizedKind::Element;
}

std::optional<DomNodeId> first_dom_node(const RealizedNode& realized) {
  if (owns_dom_node(realized)) {
    return realized.dom_node;
  }
  if (realized.kind == RealizedKind::Portal) {
    return std::nullopt;
  }
  if (realized.kind == RealizedKind::Suspense) {
    // Only the side that is showing has nodes in the host.
    return first_dom_node(*realized.children.back());
  }
  for (const std::unique_ptr<RealizedNode>& child : realized.children) {
    if (const auto first = first_dom_node(*child); first.has_value()) {
      return first;
    }
  }
  return std::nullopt;
}

void collect_dom_nodes(const RealizedNode& realized, std::vector<DomNodeId>& nodes) {
  if (owns_dom_node(realized)) {
    nodes.push_back(realized.dom_node);
    return;
  }
  if (realized.kind == RealizedKind::Portal) {
    return;
  }
  if (realized.kind == RealizedKind::Suspense) {
    collect_dom_nodes(*realized.children.back(), nodes);
    return;
  }
  for (const std::unique_ptr<RealizedNode>& child : realized.children) {
    collect_dom_nodes(*child, nodes);
  }
}

bool shows_fallback(const RealizedNode& boundary) {
  return boundary.kind == RealizedKind::Suspense && boundary.children.size() == 2;
}

RealizedNode* nearest_suspense(const RealizedNode& position) {
  for (RealizedNode* ancestor = position.parent; ancestor != nullptr; ancestor = ancestor->parent) {
    if (ancestor->kind == RealizedKind::Suspense) {
      return ancestor;
    }
  }
  return nullptr;
}

DomNodeId dom_parent(const RealizedNode& realized, DomNodeId root_host) {
  const RealizedNode* below = &realized;
  for (const RealizedNode* ancestor = realized.parent; ancestor != nullptr;
       below = ancestor, ancestor = ancestor->parent) {
    if (ancestor->kind == RealizedKind::Element) {
      return ancestor->dom_node;
    }
    if (ancestor->kind == RealizedKind::Portal) {
      return ancestor->portal->target;
    }
    if (shows_fallback(*ancestor) && below == ancestor->children.front().get()) {
      return *ancestor->suspense->offscreen_host;
    }
  }
  return root_host;
}

std::optional<DomNodeId> next_anchor(const RealizedNode& realized) {
  const RealizedNode* current = &realized;
  while (current->parent != nullptr) {
    const RealizedNode& owner = *current->parent;
    if (owner.kind == RealizedKind::Portal) {
      // The portal's content sits before its inner sibling, if any.
      return owner.portal->before;
    }
    if (shows_fallback(owner) && current == owner.children.front().get()) {
      // Waiting content sits at the end of the offscreen host.
      return std::nullopt;
    }
    const auto self = std::find_if(
        owner.children.begin(), owner.children.end(),
        [current](const std::unique_ptr<RealizedNode>& child) { return child.get() == current; });
    // A position still being mounted by a keyed pass is not in its
    // owner's list yet, so nothing follows it there.
    if (self != owner.children.end()) {
      for (auto sibling = self + 1; sibling != owner.children.end(); ++sibling) {
        if (const auto first = first_dom_node(**sibling); first.has_value()) {
          return first;
        }
      }
    }
    if (owner.kind == RealizedKind::Element) {
      return std::nullopt;
    }
    current = &owner;
  }
  return std::nullopt;
}

Placement child_placement(const RealizedNode& owner, DomNodeId root_host) {
  switch (owner.kind) {
    case RealizedKind::Element:
      return Placement{owner.dom_node, std::nullopt};
    case RealizedKind::Portal:
      return Placement{owner.portal->target, owner.portal->before};
    default:
      return Placement{dom_parent(owner, root_host), next_anchor(owner)};
  }
}

std::optional<DomNodeId> binding_root_above(const RealizedNode& realized) {
  for (const RealizedNode* ancestor = realized.parent; ancestor != nullptr;
       ancestor = ancestor->parent) {
    if (ancestor->kind == RealizedKind::Portal) {
      return std::nullopt;
    }
    if (ancestor->kind == RealizedKind::Element) {
      return ancestor->binding_root;
    }
  }
  return std::nullopt;
}

namespace {

struct EnclosingScopeContext {
  ComponentScope* enclosing_scope{nullptr};
  std::vector<ContextEntry> inherited_context;
};

EnclosingScopeContext find_enclosing_scope_context(const RealizedNode& realized) {
  EnclosingScopeContext result;
  for (const RealizedNode* ancestor = realized.parent; ancestor != nullptr;
       ancestor = ancestor->parent) {
    if (ancestor->component_scope != nullptr) {
      result.enclosing_scope = ancestor->component_scope.get();
      break;
    }
    if (ancestor->kind != RealizedKind::Context) {
      continue;
    }
    if (const auto* context_node = std::get_if<ContextNode>(&ancestor->node_copy)) {
      result.inherited_context.push_back(make_context_entry(*context_node));
    }
  }
  return result;
}

}  // namespace

ComponentScope* enclosing_scope(const RealizedNode& realized) {
  return find_enclosing_scope_context(realized).enclosing_scope;
}

std::vector<ContextEntry> enclosing_context(const RealizedNode& realized) {
  return find_enclosing_scope_context(realized).inherited_context;
}

std::optional<std::string> inherited_namespace(const RealizedNode& realized) {
  for (const RealizedNode* ancestor = realized.parent;
       ancestor != nullptr && ancestor->kind != RealizedKind::Portal; ancestor = ancestor->parent) {
    if (ancestor->kind == RealizedKind::Element) {
      return ancestor->children_namespace;
    }
  }
  return std::nullopt;
}

}  // namespace graft

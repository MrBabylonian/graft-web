#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "graft/dom.hpp"
#include "graft/node.hpp"
#include "graft/scope.hpp"
#include "graft/pending_work.hpp"

// The mounted tree the reconciler keeps, and the questions that can
// be answered from its shape alone.
namespace graft {

// What a realized position holds. Text and element positions own
// a dom node; the others are transparent: their dom nodes are the
// ones their children own. A position is Unmounted until mounting
// gives it a kind, so a half-built one never claims a dom node it
// does not have.
enum class RealizedKind { Unmounted, Text, Element, Context, Component, Fragment, Portal, Suspense };

class Reconciler;
struct RealizedNode;

// A component waiting behind a Suspense boundary.
struct SuspendedComponent {
  std::size_t scope_id{0};
  std::weak_ptr<void> liveness;
  PendingWork pending_work;
};

// A boundary's runtime state. Callbacks that pending work runs when
// they finish hold it weakly, so a removed boundary drops them.
struct SuspenseState {
  Reconciler* reconciler{nullptr};
  RealizedNode* position{nullptr};
  // Where the children wait while the fallback shows; created the
  // first time it is needed.
  std::optional<DomNodeId> offscreen_host;
  std::vector<SuspendedComponent> suspended;
};

// Where a portal's content goes.
struct PortalTarget {
  DomNodeId target;
  std::optional<DomNodeId> before;
};

// Where a mounted position's dom nodes go: under parent, before
// the given node, or at the end when there is none.
struct Placement {
  DomNodeId parent;
  std::optional<DomNodeId> before;
};

// One realized position in the host tree. Children are stored in
// render order and never move in memory, so a position keeps a
// stable pointer to its owner (null for the root). node_copy holds
// the last mounted or reconciled node for the tree at this
// position, which the equality check compares against.
struct RealizedNode {
  RealizedKind kind{RealizedKind::Unmounted};
  DomNodeId dom_node;
  RealizedNode* parent{nullptr};
  std::optional<std::string> key;

  // A component position carries a scope; a portal records the
  // host node its content renders into. A Suspense position's
  // children are its content (a fragment position, always first)
  // and, only while it shows, its fallback.
  std::unique_ptr<ComponentScope> component_scope;
  std::optional<PortalTarget> portal;
  std::shared_ptr<SuspenseState> suspense;

  // Declared after the scope so destruction takes the children
  // first: their cleanups run before their parent's, as on removal.
  std::vector<std::unique_ptr<RealizedNode>> children;
  Node node_copy;
  // Set once a text or element position's node is in a parent, so
  // taking it out is only asked for when there is something to take.
  bool is_placed{false};
  // Set while a patch is unfinished; one that failed leaves it set,
  // so the next update does not skip this position as unchanged.
  bool needs_patch{false};

  // For an element: the node its event handlers' capture-phase
  // listeners attach to, and the namespace it hands to descendants
  // that declare none.
  std::optional<DomNodeId> binding_root;
  std::optional<std::string> children_namespace;

  // Drops everything the position realized, keeping its place in
  // the tree, so the position can be mounted again.
  void reset_content() {
    kind = RealizedKind::Unmounted;
    dom_node = DomNodeId{};
    key.reset();
    children.clear();
    node_copy = Node{TextNode{}};
    component_scope.reset();
    portal.reset();
    suspense.reset();
    binding_root.reset();
    children_namespace.reset();
    needs_patch = false;
    is_placed = false;
  }
};

// True for the positions that own a dom node: text and elements.
[[nodiscard]] bool owns_dom_node(const RealizedNode& realized);

// The first dom node the position puts in its host, looking through
// transparent positions. A portal puts nothing in its own host.
[[nodiscard]] std::optional<DomNodeId> first_dom_node(const RealizedNode& realized);

// Appends the dom nodes the position puts in its host, in order.
void collect_dom_nodes(const RealizedNode& realized, std::vector<DomNodeId>& nodes);

// True while the boundary shows its fallback: its content then waits
// in the boundary's offscreen host.
[[nodiscard]] bool shows_fallback(const RealizedNode& boundary);

// The nearest boundary above the position, or null.
[[nodiscard]] RealizedNode* nearest_suspense(const RealizedNode& position);

// The host node the position's own dom nodes are children of;
// root_host is the node the whole tree is mounted in.
[[nodiscard]] DomNodeId dom_parent(const RealizedNode& realized, DomNodeId root_host);

// The dom node that follows everything the position owns in its
// host: the first node of the next sibling position, looking
// through transparent owners. Nothing means the end of the host.
[[nodiscard]] std::optional<DomNodeId> next_anchor(const RealizedNode& realized);

// Where new children of owner go.
[[nodiscard]] Placement child_placement(const RealizedNode& owner, DomNodeId root_host);

// The capture root for an element mounted at this position: the
// root of the nearest element above it, or none when the position is
// a top-level one (a portal starts a new root).
[[nodiscard]] std::optional<DomNodeId> binding_root_above(const RealizedNode& realized);

// The nearest enclosing component scope and the inherited context
// entries from ContextNode ancestors between the position and it.
struct EnclosingScopeContext {
  ComponentScope* scope{nullptr};
  std::vector<ContextEntry> inherited_context;
};

// The scope of the component the position is mounted inside, or null.
[[nodiscard]] ComponentScope* enclosing_scope(const RealizedNode& realized);
[[nodiscard]] EnclosingScopeContext enclosing_scope_context(const RealizedNode& realized);

// Context entries from the context node ancestors between this
// position and its enclosing component scope, nearest first.
[[nodiscard]] std::vector<ContextEntry> enclosing_context(const RealizedNode& realized);

// The namespace the nearest element above hands down. A portal's
// content sits in another host, so the walk stops there.
[[nodiscard]] std::optional<std::string> inherited_namespace(const RealizedNode& realized);

}  // namespace graft

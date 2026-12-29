#pragma once

#include <cstddef>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include "graft/component.hpp"
#include "graft/dom.hpp"
#include "graft/error.hpp"
#include "graft/event_delegator.hpp"
#include "graft/node.hpp"
#include "graft/realized_tree.hpp"
#include "graft/scope.hpp"
#include "graft/pending_work.hpp"

namespace graft {

// Reconciles a Node tree against a Dom and keeps it in sync
// across updates: elements by tag, text by content, components in
// place, children by key when keyed and by position when not.
// Subtrees whose nodes compare equal are left untouched.
class Reconciler {
 public:
  explicit Reconciler(Dom& dom) : dom_{dom} {}
  ~Reconciler();

  Reconciler(const Reconciler&) = delete;
  Reconciler& operator=(const Reconciler&) = delete;

  // Realizes the node tree under parent and returns the dom node
  // the content lives at.
  std::expected<DomNodeId, DomError> mount(Node node, DomNodeId parent);

  // Adopts the parent's existing children as the realization of
  // node, instead of creating new dom nodes: the parent holds the
  // markup render_to_string produced for the same tree. Handlers
  // and element refs attach to the adopted nodes. A text node whose
  // content differs from the markup is replaced. Any other
  // difference fails with HydrationMismatch and leaves the parent
  // empty, ready for a fresh mount.
  std::expected<DomNodeId, DomError> hydrate(Node node, DomNodeId parent);

  // Reconciles the new tree against the mounted one. Returns the
  // content's current host node.
  std::expected<DomNodeId, DomError> update(Node next_node);

  // Removes the content from its host.
  std::expected<void, DomError> remove();

  // Runs the handlers the target has for the event, as a capture
  // listener would.
  EventOutcome dispatch_event(std::string_view event_name, DomNodeId target, Event event);

 private:
  // The mount parent: where root content attaches.
  DomNodeId root_id_{};

  // The children of a host being hydrated, consumed in order as the
  // tree adopts them.
  struct HydrationCursor;

  // Realizes node at realized, placing its dom nodes at placement.
  // With a hydration cursor the dom nodes are adopted from it
  // instead of created and placed. A failed mount leaves the
  // position unmounted.
  std::expected<void, DomError> mount_node(Node node, RealizedNode& realized, Placement placement,
                                           HydrationCursor* hydration = nullptr);

  // Mounts each child as a new last position of owner.
  std::expected<void, DomError> mount_children(std::span<const Node> children, RealizedNode& owner,
                                               Placement placement, HydrationCursor* hydration);

  // The work of mount_node, which may leave a failed position half
  // built.
  std::expected<void, DomError> realize_node(Node node, RealizedNode& realized,
                                             Placement placement, HydrationCursor* hydration);


  // Detaches the position and everything below it. When
  // host_removes_subtree is set, an ancestor element's removal
  // already takes this position's dom nodes with it.
  std::expected<void, DomError> detach_node(RealizedNode& realized, bool host_removes_subtree);

  // Brings the position in line with next_node, leaving an equal one
  // untouched.
  std::expected<void, DomError> reconcile_node(const Node& next_node, RealizedNode& realized);

  // Writes the form state of the elements around a position that
  // changed by itself: a select can only show a value once the option
  // for it exists.
  std::expected<void, DomError> reapply_form_state_around(const RealizedNode& position);

  // The work of reconcile_node for a position that has to be walked.
  std::expected<void, DomError> patch_node(const Node& next_node, RealizedNode& realized);

  // Tears the position down and mounts next_node in its place.
  std::expected<void, DomError> replace_node(const Node& next_node, RealizedNode& realized);

  std::expected<void, DomError> patch_attributes(const ElementNode& previous_element,
                                                  const ElementNode& next_element, DomNodeId dom_node);

  std::expected<void, DomError> reconcile_children(const std::vector<Node>& next_children,
                                                   RealizedNode& owner);

  std::expected<void, DomError> reconcile_keyed_children(const std::vector<Node>& next_children,
                                                         RealizedNode& owner);

  // A component position's one child: mounts it the first time,
  // reconciles it afterwards.
  std::expected<void, DomError> reconcile_single_child(const Node& next_node, RealizedNode& owner);

  // The result of one render pass of a component position.
  struct ComponentRender {
    Node tree;
    // The pass ended behind pending work: the tree is a placeholder
    // and the position keeps what it showed before.
    bool suspended{false};
  };

  // Re-renders the component behind a component position and keeps
  // its boundary's list of suspended components current, refreshing
  // its inherited context from its live realized ancestors first.
  std::expected<ComponentRender, DomError> rerender_component(ComponentScope& scope);

  // One render pass for a scope whose inherited context the caller
  // has already set.
  std::expected<ComponentRender, DomError> render_component(ComponentScope& scope);

  // Suspense. A boundary mounts its children where it sits; while a
  // component below it is suspended, the children move to an offscreen
  // host and the fallback takes their place. refresh_suspense
  // brings the boundary in line with its suspended components, and
  // runs once a mount or reconcile has finished with the boundary,
  // never in the middle of one.
  struct SuspenseRefreshTask;
  std::expected<void, DomError> mount_suspense(Node node, RealizedNode& realized,
                                               Placement placement, HydrationCursor* hydration);
  std::expected<void, DomError> reconcile_suspense(const Node& next_node, RealizedNode& realized);
  std::expected<void, DomError> register_pending_work(ComponentScope& scope,
                                                    const PendingWork& pending_work);
  void release_pending_work(ComponentScope& scope);
  // While hydrating, the boundary's neighbours are not mounted yet, so
  // the position is given: the node the switch inserts before.
  std::expected<void, DomError> refresh_suspense(
      RealizedNode& boundary, std::optional<DomNodeId> insert_before = std::nullopt);
  std::expected<void, DomError> show_suspense_fallback(RealizedNode& boundary,
                                                       std::optional<DomNodeId> insert_before);
  std::expected<void, DomError> hide_suspense_fallback(RealizedNode& boundary,
                                                       std::optional<DomNodeId> insert_before);
  std::expected<DomNodeId, DomError> offscreen_host_of(SuspenseState& state);

  RealizedNode& add_child(RealizedNode& owner);
  std::expected<void, DomError> place_node(DomNodeId node_id, Placement placement);

  // The marker comments hydration found directly in the host.
  std::vector<DomNodeId> marker_comments_;

  Dom& dom_;
  EventDelegator events_{dom_};
  std::unique_ptr<RealizedNode> root_;
};

}  // namespace graft
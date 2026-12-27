// The Suspense part of the reconciler: mounting boundaries, keeping
// their list of waiting components, and switching between content
// and fallback.
#include <algorithm>
#include <utility>

#include "graft/reconciler.hpp"
#include "graft/hydration_markers.hpp"
#include "graft/failure_reporter.hpp"
#include "graft/scheduler.hpp"
#include "hydration_cursor.hpp"

namespace graft {

namespace {

// A boundary without a fallback shows nothing while suspended.
const Node& fallback_of(const SuspenseNode& suspense_node) {
  static const Node nothing{FragmentNode{}};
  return suspense_node.fallback != nullptr ? *suspense_node.fallback : nothing;
}

}  // namespace

// Brings a boundary in line with its suspended components once the
// scheduler gets to it. Holds the boundary weakly: one removed in the
// meantime has nothing left to refresh.
struct Reconciler::SuspenseRefreshTask final : ScheduledTask {
  explicit SuspenseRefreshTask(std::weak_ptr<SuspenseState> state) : state(std::move(state)) {}

  void run() override {
    if (const std::shared_ptr<SuspenseState> locked = state.lock()) {
      // On failure the boundary keeps the side it was showing.
      auto result = locked->reconciler->refresh_suspense(*locked->position);
      if (result.has_value()) {
        result = locked->reconciler->reapply_form_state_around(*locked->position);
      }
      if (!result.has_value()) {
        FailureReporter::shared().report_recoverable("a suspense boundary could not switch: " +
                                                result.error().message());
      }
    }
  }

  std::weak_ptr<SuspenseState> state;
};

std::expected<void, DomError> Reconciler::mount_suspense(Node node, RealizedNode& realized,
                                                     Placement placement,
                                                     HydrationCursor* hydration) {
  const auto& suspense_node = std::get<SuspenseNode>(node);
  realized.kind = RealizedKind::Suspense;
  realized.key = suspense_node.key;
  realized.suspense = std::make_shared<SuspenseState>();
  realized.suspense->reconciler = this;
  realized.suspense->position = &realized;

  // Hydrating: the markup opens with a marker saying which side the
  // server rendered.
  bool markup_holds_fallback = false;
  if (hydration != nullptr) {
    const DomChild* opening = hydration->take();
    if (opening == nullptr || opening->kind != DomChildKind::Comment ||
        (opening->text_content != SUSPENSE_CONTENT_MARKER &&
         opening->text_content != SUSPENSE_FALLBACK_MARKER)) {
      return std::unexpected{hydration_mismatch("the start of a suspense boundary", opening)};
    }
    markup_holds_fallback = opening->text_content == SUSPENSE_FALLBACK_MARKER;
  }

  RealizedNode& content = add_child(realized);
  content.kind = RealizedKind::Fragment;
  content.node_copy = Node{FragmentNode{}};
  if (!markup_holds_fallback) {
    // The content is mounted (or adopted) in place first. A component
    // that suspends while mounting only registers itself; the refresh
    // below moves the content aside once all of it exists.
    if (auto children_result =
            mount_children(suspense_node.children, content, placement, hydration);
        !children_result) {
      return children_result;
    }
    // A suspended component renders nothing, so the markup the server
    // rendered for it has no owner to adopt it.
    if (hydration != nullptr && !realized.suspense->suspended.empty()) {
      return std::unexpected{DomError{
          DomErrorKind::HydrationMismatch,
          "a component suspended while hydrating a suspense boundary whose markup holds its "
          "content"}};
    }
  } else {
    // The markup holds the fallback, which is adopted. The children
    // have no markup to adopt: they mount fresh, out of the host,
    // where a suspended boundary keeps them.
    RealizedNode& fallback = add_child(realized);
    auto offscreen_result = offscreen_host_of(*realized.suspense);
    if (!offscreen_result.has_value()) {
      return std::unexpected{offscreen_result.error()};
    }
    if (auto fallback_result =
            mount_node(fallback_of(suspense_node), fallback, placement, hydration);
        !fallback_result) {
      return fallback_result;
    }
    if (auto children_result = mount_children(suspense_node.children, content,
                                              Placement{*offscreen_result, std::nullopt}, nullptr);
        !children_result) {
      return children_result;
    }
  }

  std::optional<DomNodeId> closing_marker;
  if (hydration != nullptr) {
    const DomChild* closing = hydration->take();
    if (closing == nullptr || closing->kind != DomChildKind::Comment ||
        closing->text_content != SUSPENSE_END_MARKER) {
      return std::unexpected{hydration_mismatch("the end of a suspense boundary", closing)};
    }
    closing_marker = closing->id;
  }
  realized.node_copy = std::move(node);
  // Neighbours below a hydrating boundary are not mounted yet, so a
  // switch inserts before the closing marker instead of looking for
  // the next sibling.
  return refresh_suspense(realized, closing_marker);
}

std::expected<void, DomError> Reconciler::reconcile_suspense(const Node& next_node,
                                                         RealizedNode& realized) {
  const auto& next_suspense = std::get<SuspenseNode>(next_node);
  // The content position stays a fragment holding the children; the
  // boundary's own node_copy is what the equality check reads.
  if (auto content_result = reconcile_children(next_suspense.children, *realized.children.front());
      !content_result) {
    return content_result;
  }
  if (shows_fallback(realized)) {
    if (auto fallback_result =
            reconcile_node(fallback_of(next_suspense), *realized.children.back());
        !fallback_result) {
      return fallback_result;
    }
  }
  realized.key = next_suspense.key;
  realized.node_copy = next_node;
  return refresh_suspense(realized);
}

std::expected<void, DomError> Reconciler::register_pending_work(ComponentScope& scope,
                                                          const PendingWork& pending_work) {
  if (pending_work.is_complete()) {
    return std::unexpected{DomError{DomErrorKind::InvalidSuspend,
                                    "a component suspended on work that was already complete"}};
  }
  RealizedNode* position = scope.realized();
  RealizedNode* boundary = nullptr;
  if (position != nullptr) {
    const RealizedNode* below = position;
    for (RealizedNode* ancestor = position->parent; ancestor != nullptr;
         below = ancestor, ancestor = ancestor->parent) {
      if (ancestor->kind != RealizedKind::Suspense) {
        continue;
      }
      if (shows_fallback(*ancestor) && below == ancestor->children.back().get()) {
        return std::unexpected{DomError{DomErrorKind::InvalidSuspend,
                                        "suspend() is not allowed in fallback content"}};
      }
      boundary = ancestor;
      break;
    }
  }
  if (boundary == nullptr) {
    return std::unexpected{DomError{DomErrorKind::InvalidSuspend,
                                    "a component suspended outside any Suspense boundary"}};
  }

  std::vector<SuspendedComponent>& suspended = boundary->suspense->suspended;
  const auto existing = std::find_if(suspended.begin(), suspended.end(),
                                     [&scope](const SuspendedComponent& entry) {
                                       return entry.scope_id == scope.scope_id();
                                     });
  if (existing != suspended.end()) {
    if (existing->pending_work == pending_work) {
      return {};
    }
    suspended.erase(existing);
  }
  suspended.push_back(SuspendedComponent{
      .scope_id = scope.scope_id(), .liveness = scope.liveness(), .pending_work = pending_work});

  if (!scope.should_listen_to(pending_work)) {
    return {};
  }
  // When the work completes, the component renders again, and the boundary
  // re-checks which side to show. Both wait for the scheduler.
  pending_work.on_complete([state = std::weak_ptr<SuspenseState>{boundary->suspense},
                     liveness = scope.liveness(), scope_pointer = &scope] {
    if (!liveness.expired()) {
      scope_pointer->schedule_rerender();
    }
    if (!state.expired()) {
      Scheduler::instance().push(std::make_unique<SuspenseRefreshTask>(state));
    }
  });
  return {};
}

void Reconciler::release_pending_work(ComponentScope& scope) {
  if (scope.realized() == nullptr) {
    return;
  }
  if (const RealizedNode* boundary = nearest_suspense(*scope.realized()); boundary != nullptr) {
    std::erase_if(boundary->suspense->suspended, [&scope](const SuspendedComponent& entry) {
      return entry.scope_id == scope.scope_id();
    });
  }
}

std::expected<void, DomError> Reconciler::refresh_suspense(RealizedNode& boundary,
                                                       std::optional<DomNodeId> insert_before) {
  std::erase_if(boundary.suspense->suspended, [](const SuspendedComponent& entry) {
    return entry.pending_work.is_complete() || entry.liveness.expired();
  });
  const bool should_show_fallback = !boundary.suspense->suspended.empty();
  if (should_show_fallback == shows_fallback(boundary)) {
    return {};
  }
  return should_show_fallback ? show_suspense_fallback(boundary, insert_before)
                              : hide_suspense_fallback(boundary, insert_before);
}

std::expected<DomNodeId, DomError> Reconciler::offscreen_host_of(SuspenseState& state) {
  if (!state.offscreen_host.has_value()) {
    auto parent_result = dom_.create_element("div", std::nullopt);
    if (!parent_result.has_value()) {
      return std::unexpected{parent_result.error()};
    }
    state.offscreen_host = *parent_result;
  }
  return *state.offscreen_host;
}

std::expected<void, DomError> Reconciler::show_suspense_fallback(
    RealizedNode& boundary, std::optional<DomNodeId> insert_before) {
  const Placement placement{dom_parent(boundary, root_id_),
                            insert_before.has_value() ? insert_before : next_anchor(boundary)};
  auto offscreen_result = offscreen_host_of(*boundary.suspense);
  if (!offscreen_result.has_value()) {
    return std::unexpected{offscreen_result.error()};
  }
  std::vector<DomNodeId> waiting_nodes;
  collect_dom_nodes(*boundary.children.front(), waiting_nodes);
  for (const DomNodeId waiting_node : waiting_nodes) {
    if (auto move_result = place_node(waiting_node, Placement{*offscreen_result, std::nullopt});
        !move_result) {
      return move_result;
    }
  }
  return mount_node(fallback_of(std::get<SuspenseNode>(boundary.node_copy)), add_child(boundary),
                    placement);
}

std::expected<void, DomError> Reconciler::hide_suspense_fallback(
    RealizedNode& boundary, std::optional<DomNodeId> insert_before) {
  const Placement placement{dom_parent(boundary, root_id_),
                            insert_before.has_value() ? insert_before : next_anchor(boundary)};
  // The content comes back even if part of the fallback will not go.
  const auto detach_result = detach_node(*boundary.children.back(), false);
  boundary.children.pop_back();
  std::vector<DomNodeId> waiting_nodes;
  collect_dom_nodes(*boundary.children.front(), waiting_nodes);
  for (const DomNodeId waiting_node : waiting_nodes) {
    if (auto move_result = place_node(waiting_node, placement); !move_result) {
      return move_result;
    }
  }
  return detach_result;
}

}  // namespace graft

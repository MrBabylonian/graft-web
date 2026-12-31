#pragma once

#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "graft/dom.hpp"
#include "graft/error.hpp"
#include "graft/event.hpp"
#include "graft/node.hpp"

namespace graft {

// Delegated event handling for one mounted tree: one capture phase
// listener per event type on each capture root, and the handlers of
// every element, looked up when an event arrives.
class EventDelegator {
 public:
  explicit EventDelegator(Dom& dom) : dom_{dom} {}

  EventDelegator(const EventDelegator&) = delete;
  EventDelegator& operator=(const EventDelegator&) = delete;

  // Makes bindings the handlers of element_id, answered for by the
  // listener on capture_root: attaches, reattaches with a new passive
  // mode, or removes the listener as the bindings require. An empty
  // list leaves the element with none. Returns the first DomError from
  // a listener change; the stored bindings stay in place on failure.
  std::expected<void, DomError> bind(DomNodeId element_id, DomNodeId capture_root,
                                     const std::vector<EventBinding>& bindings);

  // The element left the tree: drops its handlers and recomputes the
  // listeners of the capture roots that answered for it.
  void forget(DomNodeId element_id);

  // Runs the handlers the target has for the event, as its listener
  // would. State they set renders once all of them have run.
  EventOutcome dispatch(std::string_view event_name, DomNodeId target, Event event);

 private:
  // The handlers of one element, and the node whose capture listener
  // answers for them.
  struct ElementBindings {
    DomNodeId capture_root;
    std::vector<EventBinding> bindings;
  };

  // The innermost node of the lineage with a handler for the event,
  // when the listener on capture_root is the one that answers for it.
  // When a portal's host sits inside another listener's element both
  // see the event, and only one may dispatch it.
  [[nodiscard]] std::optional<DomNodeId> bound_target(std::string_view event_name,
                                                      const std::vector<DomNodeId>& lineage,
                                                      DomNodeId capture_root) const;

  // The passive flag the listener for (capture_root, event_name)
  // should carry, or std::nullopt when no binding answers for it.
  [[nodiscard]] std::optional<bool> desired_passive(DomNodeId capture_root,
                                                    const std::string& event_name) const;

  // The listener body for (capture_root, event_name), bound to this
  // delegator through its liveness token.
  [[nodiscard]] DomEventListener make_listener(DomNodeId capture_root,
                                               const std::string& event_name);

  // Attaches, reattaches with a new passive flag, or removes the
  // listener for one pair so it matches the current bindings.
  std::expected<void, DomError> sync_listener(DomNodeId capture_root,
                                              const std::string& event_name);

  // Syncs the listeners of every (capture root, event type) pair in
  // order, attempts every pair, and returns the first DomError.
  std::expected<void, DomError> sync_bindings(
      const std::vector<std::pair<DomNodeId, std::string>>& listener_pairs);

  Dom& dom_;
  std::map<DomNodeId, ElementBindings> bindings_;
  // The (capture root, event type) pairs with a listener attached,
  // and the passive flag that listener was attached with.
  std::map<std::pair<DomNodeId, std::string>, bool> attached_;
  // Listeners the dom keeps may outlive this object; each checks this
  // token before it touches it.
  std::shared_ptr<void> liveness_{std::make_shared<char>(0)};
};

}  // namespace graft

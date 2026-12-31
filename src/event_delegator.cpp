#include "graft/event_delegator.hpp"

#include <algorithm>

#include "graft/scheduler.hpp"

namespace graft {

namespace {

std::vector<std::string> distinct_event_names(const std::vector<EventBinding>& bindings) {
  std::vector<std::string> event_names;
  for (const EventBinding& binding : bindings) {
    if (std::ranges::find(event_names, binding.event_name) == event_names.end()) {
      event_names.push_back(binding.event_name);
    }
  }
  return event_names;
}

}  // namespace

std::expected<void, DomError> EventDelegator::bind(DomNodeId element_id, DomNodeId capture_root,
                                                   const std::vector<EventBinding>& bindings) {
  const auto previous_iterator = bindings_.find(element_id);
  const std::optional<ElementBindings> previous_bindings =
      previous_iterator == bindings_.end()
          ? std::nullopt
          : std::optional<ElementBindings>{previous_iterator->second};
  // The listener is told the stamped nodes above an event's target,
  // so an element with handlers carries an identity. One already
  // bound has it.
  if (!bindings.empty() && !previous_bindings.has_value()) {
    if (auto stamp_result = dom_.node_identity(element_id); !stamp_result.has_value()) {
      return std::unexpected{stamp_result.error()};
    }
  }
  if (bindings.empty()) {
    bindings_.erase(element_id);
  } else {
    bindings_.insert_or_assign(
        element_id, ElementBindings{.capture_root = capture_root, .bindings = bindings});
  }
  if (previous_bindings.has_value()) {
    for (const std::string& event_name : distinct_event_names(previous_bindings->bindings)) {
      if (auto sync_result = sync_listener(previous_bindings->capture_root, event_name);
          !sync_result.has_value()) {
        return sync_result;
      }
    }
  }
  for (const std::string& event_name : distinct_event_names(bindings)) {
    if (auto sync_result = sync_listener(capture_root, event_name); !sync_result.has_value()) {
      return sync_result;
    }
  }
  return {};
}

void EventDelegator::forget(DomNodeId element_id) {
  const auto found = bindings_.find(element_id);
  if (found == bindings_.end()) {
    return;
  }
  const ElementBindings previous_bindings = found->second;
  bindings_.erase(found);
  for (const std::string& event_name : distinct_event_names(previous_bindings.bindings)) {
    // A failed removal stays in attached_, so a later sync tries again.
    (void)sync_listener(previous_bindings.capture_root, event_name);
  }
}

EventOutcome EventDelegator::dispatch(std::string_view event_name, DomNodeId target,
                                      Event event) {
  // Only the target's own handlers run; an ancestor's handler of the
  // same type does not. A handler may change or remove the app, and
  // with it the bindings, so the ones to run are copied out first.
  std::vector<EventHandler> handlers;
  if (const auto found = bindings_.find(target); found != bindings_.end()) {
    for (const EventBinding& binding : found->second.bindings) {
      if (binding.event_name == event_name) {
        handlers.push_back(binding.handler);
      }
    }
  }
  const Scheduler::Hold hold;
  for (const EventHandler& handler : handlers) {
    invoke_handler(handler, event);
  }
  // Nothing of this object is touched from here: a handler may have
  // destroyed it.
  return EventOutcome{.prevents_default = event.is_default_prevented(),
                      .stops_propagation = event.is_propagation_stopped()};
}

std::optional<DomNodeId> EventDelegator::bound_target(std::string_view event_name,
                                                      const std::vector<DomNodeId>& lineage,
                                                      DomNodeId capture_root) const {
  for (const DomNodeId node_id : lineage) {
    const auto found = bindings_.find(node_id);
    if (found == bindings_.end() ||
        std::ranges::find(found->second.bindings, event_name, &EventBinding::event_name) ==
            found->second.bindings.end()) {
      continue;
    }
    if (found->second.capture_root != capture_root) {
      return std::nullopt;
    }
    return node_id;
  }
  return std::nullopt;
}

std::optional<bool> EventDelegator::desired_passive(DomNodeId capture_root,
                                                    const std::string& event_name) const {
  bool matched = false;
  for (const auto& [element_id, element_bindings] : bindings_) {
    (void)element_id;
    if (element_bindings.capture_root != capture_root) {
      continue;
    }
    for (const EventBinding& binding : element_bindings.bindings) {
      if (binding.event_name != event_name) {
        continue;
      }
      if (!binding.passive) {
        return false;
      }
      matched = true;
    }
  }
  if (!matched) {
    return std::nullopt;
  }
  return true;
}

std::expected<void, DomError> EventDelegator::sync_listener(DomNodeId capture_root,
                                                            const std::string& event_name) {
  const std::optional<bool> passive = desired_passive(capture_root, event_name);
  const std::pair<DomNodeId, std::string> pair{capture_root, event_name};
  const auto attached = attached_.find(pair);
  if (!passive.has_value()) {
    if (attached == attached_.end()) {
      return {};
    }
    if (auto remove_result = dom_.remove_event_listener(capture_root, event_name);
        !remove_result.has_value()) {
      return remove_result;
    }
    attached_.erase(pair);
    return {};
  }
  if (attached != attached_.end() && attached->second == *passive) {
    return {};
  }
  auto attach_result = dom_.set_event_listener(
      capture_root, event_name,
      [this, capture_root, event_name, alive = std::weak_ptr<void>{liveness_}](
          const std::vector<DomNodeId>& stamped_lineage, EventData event_data) -> EventOutcome {
        if (alive.expired()) {
          return {};
        }
        const std::optional<DomNodeId> target =
            bound_target(event_name, stamped_lineage, capture_root);
        if (!target.has_value()) {
          return {};
        }
        return dispatch(event_name, *target, Event{std::move(event_data)});
      },
      *passive);
  if (!attach_result.has_value()) {
    return attach_result;
  }
  attached_.insert_or_assign(pair, *passive);
  return {};
}

}  // namespace graft

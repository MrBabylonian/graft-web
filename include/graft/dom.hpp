#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "graft/error.hpp"
#include "graft/event.hpp"

namespace graft {

// Opaque handle for a node created through a Dom implementation.
// The numeric value is meaningful only to the Dom that issued it.
struct DomNodeId {
  std::uint64_t value{0};

  bool operator==(const DomNodeId&) const = default;
  auto operator<=>(const DomNodeId&) const = default;
};

// An implementation-defined token naming one host node, stable for
// the node's lifetime and comparable across calls. The browser
// implementation hands out a JS-side identity (a data-graft-id
// attribute on the element) so a DOM event can be mapped back to its
// node without a linear scan of the registry.
struct NodeIdentity {
  std::uint64_t value{0};
  bool operator==(const NodeIdentity&) const = default;
  auto operator<=>(const NodeIdentity&) const = default;
};

enum class DomChildKind { Element, Text, Comment };

// One child of a host node as hydration and host clearing see it:
// an element carries its lowercase local name, a text node its
// content, a comment its data.
struct DomChild {
  DomNodeId id;
  DomChildKind kind{DomChildKind::Element};
  std::string tag_name;
  std::string text_content;
};

// Called for an event that reached a listener, with the nodes that
// carry an identity from the event's target upwards, innermost first
// (for an event that does not bubble, the target only),
// and the data the underlying event carries.
// What it returns is applied to the dom event.
using DomEventListener = std::function<EventOutcome(
    const std::vector<DomNodeId>& stamped_lineage, EventData event_data)>;

// Called when the page location may have changed. Subscriptions are
// taken through Dom::add_location_listener and released with
// remove_location_listener.
using LocationListener = std::function<void()>;
using LocationListenerId = std::uint64_t;

// Keeps location-change subscribers; shared by Dom implementations so
// the snapshot and removal rules stay identical.
// Invariant: state_ is never null in a live registry; every constructor
// and move operation leaves it pointing at a State.
class LocationListenerRegistry {
 public:
  LocationListenerRegistry() = default;

  LocationListenerRegistry(const LocationListenerRegistry& other)
      : state_(clone_state(other.state_.get())) {}

  LocationListenerRegistry& operator=(const LocationListenerRegistry& other) {
    if (this != &other) {
      std::shared_ptr<State> replacement = clone_state(other.state_.get());
      retire_state();
      state_ = std::move(replacement);
    }
    return *this;
  }

  LocationListenerRegistry(LocationListenerRegistry&& other)
      : state_(std::make_shared<State>()) {
    // Allocate the replacement first, so an allocation failure leaves
    // other with its state intact; the swap then steals it.
    std::swap(state_, other.state_);
  }

  LocationListenerRegistry& operator=(LocationListenerRegistry&& other) {
    if (this != &other) {
      // Allocate the replacement first, so an allocation failure leaves
      // both registries with their state intact.
      std::shared_ptr<State> replacement = std::make_shared<State>();
      retire_state();
      state_ = std::move(other.state_);
      other.state_ = std::move(replacement);
    }
    return *this;
  }

  ~LocationListenerRegistry() { retire_state(); }

  [[nodiscard]] LocationListenerId add(LocationListener listener) {
    const LocationListenerId listener_id = state_->next_listener_id++;
    state_->listeners.emplace(listener_id, std::move(listener));
    return listener_id;
  }

  void remove(LocationListenerId listener_id) { state_->listeners.erase(listener_id); }

  void notify() {
    // Hold the state locally so a listener that destroys the owning Dom
    // cannot free the listener map while this loop is still using it.
    const std::shared_ptr<State> state = state_;
    std::vector<LocationListenerId> listener_ids;
    listener_ids.reserve(state->listeners.size());
    for (const auto& [listener_id, listener] : state->listeners) {
      listener_ids.push_back(listener_id);
    }
    for (const LocationListenerId listener_id : listener_ids) {
      const auto iterator = state->listeners.find(listener_id);
      if (iterator == state->listeners.end()) {
        continue;
      }
      // A copy: the listener may remove itself or others while running.
      const LocationListener listener = iterator->second;
      listener();
    }
  }

  [[nodiscard]] std::size_t size() const noexcept {
    return state_->listeners.size();
  }

  [[nodiscard]] bool empty() const noexcept {
    return state_->listeners.empty();
  }

 private:
  struct State {
    std::map<LocationListenerId, LocationListener> listeners;
    LocationListenerId next_listener_id{1};
  };

  static std::shared_ptr<State> clone_state(const State* source) {
    return source == nullptr ? std::make_shared<State>() : std::make_shared<State>(*source);
  }

  // Clearing the shared listeners makes pending notifications skip
  // callbacks once their registry has been destroyed.
  void retire_state() noexcept {
    if (state_ == nullptr) {
      return;
    }
    state_->listeners.clear();
    state_.reset();
  }

  std::shared_ptr<State> state_{std::make_shared<State>()};
};

// Abstraction over the host document. High-level runtime code
// depends only on this interface; the browser implementation is
// Embind-based and compiled only in the wasm preset. Native
// tests use a fake implementation.
class Dom {
 public:
  virtual ~Dom() = default;

  virtual std::expected<DomNodeId, DomError> create_element(
      std::string_view tag_name, std::optional<std::string_view> namespace_uri) = 0;

  virtual std::expected<DomNodeId, DomError> create_text(std::string_view text_content) = 0;

  virtual std::expected<void, DomError> set_attribute(DomNodeId node_id,
                                                        std::string_view attribute_name,
                                                        std::string_view attribute_value) = 0;

  // Boolean attributes are presence-based: present == true sets
  // the attribute, present == false removes it.
  virtual std::expected<void, DomError> set_boolean_attribute(
      DomNodeId node_id, std::string_view attribute_name, bool present) = 0;

  virtual std::expected<void, DomError> append_child(DomNodeId parent_id,
                                                      DomNodeId child_id) = 0;

  // Inserts child into parent immediately before sibling. When
  // sibling is null the child goes at the end, like append.
  virtual std::expected<void, DomError> insert_child(DomNodeId parent_id, DomNodeId child_id,
                                                      std::optional<DomNodeId> sibling) = 0;

  virtual std::expected<void, DomError> remove_child(DomNodeId parent_id,
                                                      DomNodeId child_id) = 0;

  virtual std::expected<std::optional<std::string>, DomError> get_attribute(
      DomNodeId node_id, std::string_view attribute_name) const = 0;

  // Marks the node so that listeners report it among an event's
  // stamped nodes, and returns the identity it is marked with.
  virtual std::expected<std::optional<NodeIdentity>, DomError> node_identity(
      DomNodeId node_id) const = 0;

  // The element, text and comment children of parent_id in document
  // order. Other node kinds are not reported. Comments are how the
  // server renderer marks boundaries in its markup.
  virtual std::expected<std::vector<DomChild>, DomError> child_nodes(
      DomNodeId parent_id) const = 0;

  // Registers a callback for location changes; returns its subscription id.
  virtual LocationListenerId add_location_listener(LocationListener listener) = 0;

  // Removes a subscription; unknown ids are ignored.
  virtual void remove_location_listener(LocationListenerId listener_id) = 0;

  // Notifies every currently registered listener. Implementations snapshot
  // the ids so a listener may remove itself or another listener while running;
  // a listener removed before its turn is skipped.
  virtual void notify_location_changed() = 0;

  // History access for the router. The browser implementation
  // delegates to the browser History API; push/replace take the
  // full URL (path + query) and replace the current entry with
  // the given path.
  virtual std::expected<void, DomError> push_history(std::string_view url) = 0;

  virtual std::expected<void, DomError> replace_history(std::string_view url) = 0;

  // Steps into the session history; negative goes back.
  virtual void go_history(int steps) = 0;

  // The current location as "path?query".
  virtual std::expected<std::string, DomError> current_url() const = 0;

  // Attaches a capture-phase listener for event_name on node_id, with
  // the given passive mode. One listener per (node, event type);
  // repeated calls for the same pair replace the listener and its
  // passive mode.
  virtual std::expected<void, DomError> set_event_listener(DomNodeId node_id,
                                                           std::string_view event_name,
                                                           DomEventListener listener,
                                                           bool passive = false) = 0;

  // Detaches the listener for (node_id, event_name), if one is
  // attached. Removing a pair with no listener is a successful no-op.
  virtual std::expected<void, DomError> remove_event_listener(DomNodeId node_id,
                                                              std::string_view event_name) = 0;
};

// Removes every child of host_id, whatever its kind.
inline std::expected<void, DomError> remove_all_children(Dom& dom, DomNodeId host_id) {
  auto children_result = dom.child_nodes(host_id);
  if (!children_result.has_value()) {
    return std::unexpected{children_result.error()};
  }
  for (const DomChild& child : *children_result) {
    if (auto remove_result = dom.remove_child(host_id, child.id); !remove_result.has_value()) {
      return remove_result;
    }
  }
  return {};
}

}  // namespace graft

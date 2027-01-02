#pragma once

#include <algorithm>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "graft/event.hpp"

#include "graft/dom.hpp"

namespace graft::test {

// Records every Dom call so reconciler tests can assert on
// the resulting tree without a browser.
class FakeDom final : public Dom {
 public:
  struct FakeNode {
    std::string tag_name;
    std::optional<std::string> namespace_uri;
    std::string text_content;
    bool is_text{false};
    bool is_comment{false};
    std::map<std::string, std::optional<std::string>> attributes;
    std::vector<DomNodeId> child_ids;
    // Event types with a capture-phase listener attached, in
    // attachment order.
    std::vector<std::string> listener_types;
    std::map<std::string, DomEventListener> listeners;
    std::map<std::string, bool> listener_passive;
  };

  // History: a session stack with a current index, mirroring the
  // browser History API the real Dom wraps.
  std::vector<std::string> history_stack_;
  std::size_t current_index_{0};

  std::expected<DomNodeId, DomError> create_element(
      std::string_view tag_name, std::optional<std::string_view> namespace_uri) override {
    const DomNodeId node_id{next_node_id_++};
    FakeNode fake_node;
    fake_node.tag_name = std::string{tag_name};
    if (namespace_uri.has_value()) {
      fake_node.namespace_uri = std::string{*namespace_uri};
    }
    nodes_.emplace(node_id, std::move(fake_node));
    return node_id;
  }

  // Comments only come from server markup, never from the runtime,
  // so this is not part of the Dom interface.
  DomNodeId create_comment(std::string_view data) {
    const DomNodeId node_id{next_node_id_++};
    FakeNode fake_node;
    fake_node.text_content = std::string{data};
    fake_node.is_comment = true;
    nodes_.emplace(node_id, std::move(fake_node));
    return node_id;
  }

  std::expected<DomNodeId, DomError> create_text(std::string_view text_content) override {
    const DomNodeId node_id{next_node_id_++};
    FakeNode fake_node;
    fake_node.text_content = std::string{text_content};
    fake_node.is_text = true;
    nodes_.emplace(node_id, std::move(fake_node));
    return node_id;
  }

  std::expected<void, DomError> set_attribute(DomNodeId node_id, std::string_view attribute_name,
                                               std::string_view attribute_value) override {
    const auto iterator = nodes_.find(node_id);
    if (iterator == nodes_.end()) {
      return reject(DomErrorKind::NodeNotFound, "node not found");
    }
    iterator->second.attributes[std::string{attribute_name}] = std::string{attribute_value};
    return {};
  }

  std::expected<void, DomError> set_boolean_attribute(DomNodeId node_id,
                                                       std::string_view attribute_name,
                                                       bool present) override {
    const auto iterator = nodes_.find(node_id);
    if (iterator == nodes_.end()) {
      return reject(DomErrorKind::NodeNotFound, "node not found");
    }
    if (present) {
      iterator->second.attributes[std::string{attribute_name}] = std::nullopt;
    } else {
      iterator->second.attributes.erase(std::string{attribute_name});
    }
    return {};
  }

  std::expected<void, DomError> insert_child(DomNodeId parent_id, DomNodeId child_id,
                                             std::optional<DomNodeId> sibling) override {
    if (!nodes_.contains(parent_id) || !nodes_.contains(child_id)) {
      return reject(DomErrorKind::NodeNotFound, "node not found");
    }
    if (sibling.has_value()) {
      const std::vector<DomNodeId>& parent_children = nodes_.at(parent_id).child_ids;
      if (std::find(parent_children.begin(), parent_children.end(), *sibling) ==
          parent_children.end()) {
        return reject(DomErrorKind::ChildRemovalFailed, "sibling not found");
      }
    }
    // Like the browser, placing a node that already has a parent
    // moves it.
    if (const auto current_parent = parent_of(child_id); current_parent.has_value()) {
      std::vector<DomNodeId>& current_children = nodes_.at(*current_parent).child_ids;
      current_children.erase(std::find(current_children.begin(), current_children.end(), child_id));
    }
    std::vector<DomNodeId>& child_ids = nodes_.at(parent_id).child_ids;
    placements_.push_back(child_id);
    if (!sibling.has_value()) {
      child_ids.push_back(child_id);
      return {};
    }
    child_ids.insert(std::find(child_ids.begin(), child_ids.end(), *sibling), child_id);
    return {};
  }

  std::expected<void, DomError> append_child(DomNodeId parent_id, DomNodeId child_id) override {
    return insert_child(parent_id, child_id, std::nullopt);
  }

  std::expected<void, DomError> remove_child(DomNodeId parent_id, DomNodeId child_id) override {
    const auto parent_iterator = nodes_.find(parent_id);
    if (parent_iterator == nodes_.end()) {
      return reject(DomErrorKind::NodeNotFound, "node not found");
    }
    std::vector<DomNodeId>& child_ids = parent_iterator->second.child_ids;
    const auto child_iterator = std::find(child_ids.begin(), child_ids.end(), child_id);
    if (child_iterator == child_ids.end()) {
      return reject(DomErrorKind::ChildRemovalFailed, "child not found");
    }
    child_ids.erase(child_iterator);
    return {};
  }

  std::expected<std::optional<std::string>, DomError> get_attribute(
      DomNodeId node_id, std::string_view attribute_name) const override {
    const auto iterator = nodes_.find(node_id);
    if (iterator == nodes_.end()) {
      return reject(DomErrorKind::NodeNotFound, "node not found");
    }
    const auto attribute_iterator = iterator->second.attributes.find(std::string{attribute_name});
    if (attribute_iterator == iterator->second.attributes.end()) {
      return std::optional<std::string>{std::nullopt};
    }
    return attribute_iterator->second;
  }

  // Every node's identity is its own node id: a stable token the
  // dispatch layer can map a target back to without scanning. Like
  // the browser dom, a node only carries its identity once someone
  // asked for it; fire_browser_event resolves targets through that.
  std::expected<std::optional<NodeIdentity>, DomError> node_identity(
      DomNodeId node_id) const override {
    if (nodes_.find(node_id) == nodes_.end()) {
      return reject(DomErrorKind::NodeNotFound, "node not found");
    }
    stamped_nodes_.insert(node_id);
    return std::optional<NodeIdentity>{NodeIdentity{node_id.value}};
  }

  std::expected<std::vector<DomChild>, DomError> child_nodes(DomNodeId parent_id) const override {
    const auto iterator = nodes_.find(parent_id);
    if (iterator == nodes_.end()) {
      return reject(DomErrorKind::NodeNotFound, "node not found");
    }
    std::vector<DomChild> children;
    for (const DomNodeId child_id : iterator->second.child_ids) {
      const FakeNode& child = nodes_.at(child_id);
      const DomChildKind kind = child.is_comment ? DomChildKind::Comment
                                : child.is_text  ? DomChildKind::Text
                                                 : DomChildKind::Element;
      children.push_back(DomChild{.id = child_id,
                                  .kind = kind,
                                  .tag_name = kind == DomChildKind::Element ? child.tag_name
                                                                            : std::string{},
                                  .text_content = child.text_content});
    }
    return children;
  }

  // The subtree under node_id as markup-like text, for whole-tree
  // assertions: elements as <tag>...</tag>, text as 'content'.
  [[nodiscard]] std::string describe(DomNodeId node_id) const {
    const FakeNode* node = find_node(node_id);
    if (node == nullptr) {
      return "<missing>";
    }
    if (node->is_comment) {
      return "<!--" + node->text_content + "-->";
    }
    if (node->is_text) {
      return "'" + node->text_content + "'";
    }
    std::string description = "<" + node->tag_name + ">";
    for (const DomNodeId child_id : node->child_ids) {
      description += describe(child_id);
    }
    return description + "</" + node->tag_name + ">";
  }

  [[nodiscard]] std::size_t node_count() const { return nodes_.size(); }

  [[nodiscard]] int prevented_defaults() const { return prevented_defaults_; }
  [[nodiscard]] int stopped_propagations() const { return stopped_propagations_; }

  // How many times set_event_listener was called, so tests can prove
  // an update with an unchanged passive mode does not reattach.
  [[nodiscard]] std::size_t set_event_listener_call_count() const {
    return set_event_listener_call_count_;
  }

  // The calls the dom refused, as "kind: message" text. A correct
  // runtime never issues one, even on its failure paths; the browser
  // dom throws where this one only records.
  [[nodiscard]] const std::vector<std::string>& rejected_calls() const { return rejected_calls_; }

  // Every node placed with insert_child or append_child, in call
  // order, so a test can count how many nodes an update moved.
  [[nodiscard]] const std::vector<DomNodeId>& placements() const { return placements_; }
  void clear_placements() { placements_.clear(); }

  [[nodiscard]] const FakeNode* find_node(DomNodeId node_id) const {
    const auto iterator = nodes_.find(node_id);
    return iterator == nodes_.end() ? nullptr : &iterator->second;
  }

  // Attaches the capture-phase listener the dispatch layer would
  // put on the root, recording the event type and passive mode on the
  // node so tests can assert which listeners exist.
  std::expected<void, DomError> set_event_listener(DomNodeId node_id, std::string_view event_name,
                                                    DomEventListener listener,
                                                    bool passive = false) override {
    ++set_event_listener_call_count_;
    const auto iterator = nodes_.find(node_id);
    if (iterator == nodes_.end()) {
      return reject(DomErrorKind::NodeNotFound, "node not found");
    }
    std::vector<std::string>& listener_types = iterator->second.listener_types;
    const auto type_iterator = std::find(listener_types.begin(), listener_types.end(),
                                         std::string{event_name});
    if (type_iterator == listener_types.end()) {
      listener_types.push_back(std::string{event_name});
    }
    iterator->second.listeners[std::string{event_name}] = std::move(listener);
    iterator->second.listener_passive[std::string{event_name}] = passive;
    return {};
  }

  std::expected<void, DomError> remove_event_listener(DomNodeId node_id,
                                                      std::string_view event_name) override {
    const auto iterator = nodes_.find(node_id);
    if (iterator == nodes_.end()) {
      return reject(DomErrorKind::NodeNotFound, "node not found");
    }
    const std::string type_name{event_name};
    std::erase(iterator->second.listener_types, type_name);
    iterator->second.listeners.erase(type_name);
    iterator->second.listener_passive.erase(type_name);
    return {};
  }

  // True when a listener is attached for (node_id, event_name).
  [[nodiscard]] bool has_listener(DomNodeId node_id, std::string_view event_name) const {
    return listener_is_passive(node_id, event_name).has_value();
  }

  // The passive flag of the attached listener, or std::nullopt when
  // no listener is attached for (node_id, event_name).
  [[nodiscard]] std::optional<bool> listener_is_passive(DomNodeId node_id,
                                                        std::string_view event_name) const {
    const FakeNode* node = find_node(node_id);
    if (node == nullptr) {
      return std::nullopt;
    }
    const auto iterator = node->listener_passive.find(std::string{event_name});
    if (iterator == node->listener_passive.end()) {
      return std::nullopt;
    }
    return iterator->second;
  }

  // Simulates the browser dom's delivery of a real event that
  // starts at raw_target: every capture listener for event_name on
  // raw_target or one of its ancestors fires, outermost first, and
  // each is told the stamped nodes from raw_target upwards. Each
  // listener gets its own copy of the event data.
  void fire_browser_event(DomNodeId raw_target, const std::string& event_name,
                          EventData event_data = {}) {
    // The browser's common events that stay on their target.
    static const std::set<std::string> NOT_BUBBLING{"focus",      "blur",         "scroll",
                                                    "load",       "error",        "mouseenter",
                                                    "mouseleave", "pointerenter", "pointerleave"};
    const bool bubbles = !NOT_BUBBLING.contains(event_name);
    std::vector<DomNodeId> lineage;
    std::vector<DomNodeId> stamped;
    for (std::optional<DomNodeId> current = raw_target; current.has_value();
         current = parent_of(*current)) {
      lineage.push_back(*current);
      if (stamped_nodes_.contains(*current) && (bubbles || *current == raw_target)) {
        stamped.push_back(*current);
      }
    }
    for (auto lineage_iterator = lineage.rbegin(); lineage_iterator != lineage.rend();
         ++lineage_iterator) {
      deliver(*lineage_iterator, stamped, event_name, event_data);
    }
  }

  LocationListenerId add_location_listener(LocationListener listener) override {
    return location_listeners_.add(std::move(listener));
  }

  void remove_location_listener(LocationListenerId listener_id) override {
    location_listeners_.remove(listener_id);
  }

  void notify_location_changed() override { location_listeners_.notify(); }

  [[nodiscard]] std::size_t location_listener_count() const {
    return location_listeners_.size();
  }

  // Makes the next push_history or replace_history call fail with
  // the given error, leaving the history unchanged.
  void fail_next_history_operation(DomError error) {
    next_history_error_ = std::move(error);
  }

  // Makes the next current_url call fail with the given error,
  // leaving the history unchanged.
  void fail_next_current_url(DomError error) {
    next_current_url_error_ = std::move(error);
  }

  std::expected<void, DomError> push_history(std::string_view url) override {
    if (std::optional<DomError> error = take_history_error(); error.has_value()) {
      return std::unexpected{std::move(*error)};
    }
    if (!history_stack_.empty()) {
      history_stack_.erase(history_stack_.begin() + static_cast<std::ptrdiff_t>(current_index_) + 1,
                           history_stack_.end());
    }
    history_stack_.push_back(std::string{url});
    current_index_ = history_stack_.size() - 1;
    return {};
  }

  std::expected<void, DomError> replace_history(std::string_view url) override {
    if (std::optional<DomError> error = take_history_error(); error.has_value()) {
      return std::unexpected{std::move(*error)};
    }
    if (current_index_ < history_stack_.size()) {
      history_stack_[current_index_] = std::string{url};
    }
    return {};
  }

  void go_history(int steps) override {
    const long long target = static_cast<long long>(current_index_) + steps;
    if (target < 0 || static_cast<std::size_t>(target) >= history_stack_.size()) {
      return;
    }
    const std::size_t next_index = static_cast<std::size_t>(target);
    if (next_index == current_index_) {
      return;
    }
    current_index_ = next_index;
    notify_location_changed();
  }

  std::expected<std::string, DomError> current_url() const override {
    if (std::optional<DomError> error = take_current_url_error(); error.has_value()) {
      return std::unexpected{std::move(*error)};
    }
    if (history_stack_.empty()) {
      return std::unexpected{
          DomError{DomErrorKind::HistoryOperationFailed, "no history entries"}};
    }
    return history_stack_[current_index_];
  }

  [[nodiscard]] const std::vector<std::string>& history_stack() const {
    return history_stack_;
  }

 private:
  static std::optional<DomError> take_pending_error(std::optional<DomError>& pending_error) {
    if (!pending_error.has_value()) {
      return std::nullopt;
    }
    std::optional<DomError> error = std::move(pending_error);
    pending_error.reset();
    return error;
  }

  std::optional<DomError> take_history_error() {
    return take_pending_error(next_history_error_);
  }

  std::optional<DomError> take_current_url_error() const {
    return take_pending_error(next_current_url_error_);
  }

  void deliver(DomNodeId root_id, const std::vector<DomNodeId>& stamped_lineage,
               const std::string& event_name, const EventData& event_data) {
    const auto root_iterator = nodes_.find(root_id);
    if (root_iterator == nodes_.end()) {
      return;
    }
    const auto listener_iterator = root_iterator->second.listeners.find(event_name);
    if (listener_iterator == root_iterator->second.listeners.end()) {
      return;
    }
    // A copy: the listener may replace itself while it runs.
    const DomEventListener listener = listener_iterator->second;
    const EventOutcome outcome = listener(stamped_lineage, event_data);
    prevented_defaults_ += outcome.prevents_default ? 1 : 0;
    stopped_propagations_ += outcome.stops_propagation ? 1 : 0;
  }

  std::unexpected<DomError> reject(DomErrorKind kind, std::string message) const {
    rejected_calls_.push_back(message);
    return std::unexpected{DomError{kind, std::move(message)}};
  }

  [[nodiscard]] std::optional<DomNodeId> parent_of(DomNodeId node_id) const {
    for (const auto& [candidate_id, candidate] : nodes_) {
      if (std::find(candidate.child_ids.begin(), candidate.child_ids.end(), node_id) !=
          candidate.child_ids.end()) {
        return candidate_id;
      }
    }
    return std::nullopt;
  }

  std::map<DomNodeId, FakeNode> nodes_;
  LocationListenerRegistry location_listeners_;
  std::optional<DomError> next_history_error_;
  mutable std::optional<DomError> next_current_url_error_;
  mutable std::set<DomNodeId> stamped_nodes_;
  mutable std::vector<std::string> rejected_calls_;
  std::vector<DomNodeId> placements_;
  std::uint64_t next_node_id_{1};
  int prevented_defaults_{0};
  int stopped_propagations_{0};
  std::size_t set_event_listener_call_count_{0};
};

}  // namespace graft::test

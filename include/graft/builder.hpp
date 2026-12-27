#pragma once

#include <concepts>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "graft/event.hpp"
#include "graft/node.hpp"

namespace graft {

template <typename Value>
concept AttributeValue = !std::convertible_to<Value, std::string_view> &&
                         (std::convertible_to<Value, std::string> || std::integral<Value> ||
                          std::floating_point<Value>) &&
                         !std::same_as<std::decay_t<Value>, bool>;

inline Node text_node(std::string_view text_content) {
  return Node{TextNode{std::string{text_content}}};
}

class ElementBuilder {
 public:
  ElementBuilder(std::string tag_name,
                 std::optional<std::string> namespace_uri = std::nullopt)
      : node_{.tag_name = std::move(tag_name), .namespace_uri = std::move(namespace_uri)} {}

  template <typename Self>
  Self&& attribute(this Self&& self, std::string_view name, std::string_view value) {
    self.node_.attributes.push_back(Attribute{std::string{name}, std::string{value}});
    return std::forward<Self>(self);
  }

  template <typename Self, AttributeValue Value>
  Self&& attribute(this Self&& self, std::string_view name, Value value) {
    if constexpr (std::integral<Value> || std::floating_point<Value>) {
      self.node_.attributes.push_back(Attribute{std::string{name}, std::to_string(value)});
    } else {
      self.node_.attributes.push_back(Attribute{std::string{name}, std::string{value}});
    }
    return std::forward<Self>(self);
  }

  template <typename Self>
  Self&& boolean_attribute(this Self&& self, std::string_view name, bool present) {
    if (name == "checked") {
      self.node_.checked = present;
    }
    if (present) {
      self.node_.attributes.push_back(Attribute{std::string{name}, std::nullopt});
    }
    return std::forward<Self>(self);
  }

  template <typename Self, EventHandlerCallable HandlerCallable>
  Self&& event(this Self&& self, std::string_view event_name, HandlerCallable&& handler) {
    return std::forward<Self>(self).event(event_name, std::forward<HandlerCallable>(handler), false);
  }

  template <typename Self, EventHandlerCallable HandlerCallable>
  Self&& event(this Self&& self, std::string_view event_name, HandlerCallable&& handler, bool passive) {
    self.node_.event_bindings.push_back(EventBinding{
        .event_name = std::string{event_name},
        .handler = make_handler(std::forward<HandlerCallable>(handler)),
        .passive = passive,
    });
    return std::forward<Self>(self);
  }

  template <typename Self>
  Self&& child(this Self&& self, Node node) {
    self.node_.children.push_back(std::move(node));
    return std::forward<Self>(self);
  }

  template <typename Self, typename KeyValue>
  Self&& key(this Self&& self, KeyValue key) requires(
      std::convertible_to<KeyValue, std::string_view> ||
      ((std::integral<KeyValue> || std::floating_point<KeyValue>) &&
       !std::same_as<std::decay_t<KeyValue>, bool>)) {
    if constexpr (std::integral<KeyValue> || std::floating_point<KeyValue>) {
      self.node_.key = std::to_string(key);
    } else {
      self.node_.key = std::string{key};
    }
    return std::forward<Self>(self);
  }

  // Gives the handle the mounted host node while the element is in
  // the tree.
  template <typename Self>
  Self&& element_ref(this Self&& self, const ElementRef& element_ref) {
    self.node_.element_ref = element_ref;
    return std::forward<Self>(self);
  }

  [[nodiscard]] Node build() const& { return Node{node_}; }
  [[nodiscard]] Node build() && { return Node{std::move(node_)}; }

 private:
  ElementNode node_;
};

template <typename ValueType>
Node provide_value(ValueType value, std::vector<Node> children) {
  return Node{ContextNode{
      .value_type = typeid(ValueType),
      .value_storage = std::make_shared<ValueType>(std::move(value)),
      .children = std::move(children),
  }};
}

// Renders content into an existing dom node outside the
// component's own subtree: at the end of target, or in front of
// before, which must be a child of it.
inline Node portal(Node content, DomNodeId target, std::optional<DomNodeId> before = std::nullopt) {
  return Node{PortalNode{
      .target = target,
      .before = before,
      .content = std::make_shared<Node>(std::move(content)),
  }};
}

// A Suspense boundary: shows fallback while any component in children
// is suspended (see suspend() in suspense.hpp), children otherwise.
inline Node suspense(Node fallback, std::vector<Node> children,
                     std::optional<std::string> key = std::nullopt) {
  return Node{SuspenseNode{
      .key = std::move(key),
      .fallback = std::make_shared<Node>(std::move(fallback)),
      .children = std::move(children),
  }};
}

inline ElementBuilder element(std::string_view tag_name,
                             std::optional<std::string_view> namespace_uri = std::nullopt) {
  std::optional<std::string> owned_namespace_uri;
  if (namespace_uri.has_value()) {
    owned_namespace_uri = std::string{*namespace_uri};
  }
  return ElementBuilder{std::string{tag_name}, std::move(owned_namespace_uri)};
}

}  // namespace graft

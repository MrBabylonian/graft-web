#pragma once

#include <concepts>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <typeindex>
#include <type_traits>
#include <vector>

#include "graft/dom.hpp"
#include "graft/event.hpp"
#include "graft/element_ref.hpp"

namespace graft {

// What a node key accepts: text, or a number other than a boolean.
template <typename KeyValue>
concept ValidKeyValue =
    std::convertible_to<KeyValue, std::string_view> ||
    ((std::integral<KeyValue> || std::floating_point<KeyValue>) &&
     !std::same_as<std::decay_t<KeyValue>, bool>);

namespace detail {

// Text form of a scalar attribute or key value.
template <typename Value>
std::string to_text(const Value& value) {
  if constexpr (std::integral<Value> || std::floating_point<Value>) {
    return std::to_string(value);
  } else {
    return std::string{value};
  }
}

}  // namespace detail

// The one conversion element and component keys both use.
template <ValidKeyValue KeyValue>
std::string normalize_key(const KeyValue& key) {
  return detail::to_text(key);
}

class ComponentBase;
class ComponentScope;

struct EventBinding {
  std::string event_name;
  EventHandler handler;
  bool passive{false};
};

// An attribute with no value represents a boolean attribute in
// its present state. Presence is decided by set_boolean_attribute
// at Dom level; this model only records the attribute name.
struct Attribute {
  std::string name;
  std::optional<std::string> value;

  bool operator==(const Attribute&) const = default;
};

struct TextNode {
  std::string text_content;

  bool operator==(const TextNode&) const = default;
};

struct Node;



struct ElementNode {
  std::string tag_name;
  std::optional<std::string> namespace_uri;
  std::vector<Attribute> attributes;
  std::vector<EventBinding> event_bindings;
  std::vector<Node> children;
  std::optional<std::string> key;
  // Whether the app holds a control checked or unchecked. Markup only
  // carries the attribute when it is checked, so "unchecked" has to be
  // remembered here to be written back.
  std::optional<bool> checked;
  // Set by the builder's element_ref(...): the reconciler stores the
  // mounted host node in it on attach and clears it on removal.
  std::optional<ElementRef> element_ref;
};

struct ContextNode {
  std::type_index value_type;
  std::shared_ptr<const void> value_storage;
  std::vector<Node> children;
};

// A function component position in the virtual tree. The factory
// constructs the component object on every pass; a position keeps
// its hooks while the objects have the same identity.
struct ComponentNode {
  std::function<std::unique_ptr<ComponentBase>()> construct_component;
  std::optional<std::string> key;
};

// A bare run of sibling nodes with no element wrapping them.
// Reconciled like an element's children, without a host node.
struct FragmentNode {
  std::optional<std::string> key;
  std::vector<Node> children;
};



// Renders its content into an existing host node that lives
// outside the component's own subtree. Event delegation still
// runs through the application root: portal content keeps the
// same handler bindings, only its placement differs.
struct PortalNode {
  // Where the content goes, and the child of it to stay in front of.
  DomNodeId target;
  std::optional<DomNodeId> before;
  // Node is incomplete here; the pointer keeps the kind
  // copyable so the variant's operations compile. The portal
  // owns its content exclusively — the reconciler moves it, it
  // is never shared.
  std::shared_ptr<Node> content;
};
// A boundary that shows its fallback while any component below it
// is suspended, and its children otherwise. Children keep their
// state across the switch: while suspended they stay mounted,
// out of the host.
struct SuspenseNode {
  std::optional<std::string> key;
  // Node is incomplete here, like the portal's content; the
  // boundary owns the fallback exclusively.
  std::shared_ptr<Node> fallback;
  std::vector<Node> children;
};

// The virtual DOM tree, as a closed variant of node kinds.
// Keys are carried by the kinds that can be reordered as a
// child; text has none because reconciliation never moves it
// across positions.
struct Node : std::variant<TextNode, ElementNode, ContextNode, ComponentNode, FragmentNode, PortalNode,
                           SuspenseNode> {
  using std::variant<TextNode, ElementNode, ContextNode, ComponentNode, FragmentNode, PortalNode,
                     SuspenseNode>::variant;

  [[nodiscard]] const std::optional<std::string>* node_key() const {
    return std::visit(
        [](const auto& node) -> const std::optional<std::string>* {
          using NodeKind = std::decay_t<decltype(node)>;
          if constexpr (requires { node.key; }) {
            return &node.key;
          } else {
            return nullptr;
          }
        },
        *this);
  }
};

}  // namespace graft

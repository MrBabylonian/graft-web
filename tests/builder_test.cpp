#include <gtest/gtest.h>

#include <functional>
#include <string>
#include <string_view>

#include "graft/builder.hpp"

using namespace graft;

// Both handler shapes satisfy the event() concept constraint.
static_assert(requires { element("button").event("click", [] {}); });
static_assert(requires { element("button").event("click", [](Event) {}); });
static_assert(requires { element("button").event("click", [] {}, true); });

struct BuilderComponentProps {
  int number{0};
};

Node builder_component_view(BuilderComponentProps props) {
  return text_node(std::to_string(props.number));
}

static_assert(requires {
  component<BuilderComponentProps>(&builder_component_view, BuilderComponentProps{.number = 1});
});
static_assert(requires {
  component<BuilderComponentProps>(&builder_component_view, BuilderComponentProps{.number = 1}, 7);
});

struct BuilderMoveOnlyProps {
  int number{0};
  BuilderMoveOnlyProps() = default;
  BuilderMoveOnlyProps(const BuilderMoveOnlyProps&) = delete;
  BuilderMoveOnlyProps& operator=(const BuilderMoveOnlyProps&) = delete;
  BuilderMoveOnlyProps(BuilderMoveOnlyProps&&) = default;
  BuilderMoveOnlyProps& operator=(BuilderMoveOnlyProps&&) = default;
};

// A boolean is not a key value, for elements, the key converter or components.
template <typename KeyValue>
concept CanNormalizeKey = requires(KeyValue key) { normalize_key(key); };

template <typename KeyValue>
concept CanKeyElement = requires(KeyValue key) { element("li").key(key); };

template <typename KeyValue>
concept CanKeyComponent = requires(BuilderComponentProps props, KeyValue key) {
  component<BuilderComponentProps>(&builder_component_view, props, key);
};

static_assert(ValidKeyValue<int>);
static_assert(!ValidKeyValue<bool>);
static_assert(CanNormalizeKey<int>);
static_assert(!CanNormalizeKey<bool>);
static_assert(CanKeyElement<std::string_view>);
static_assert(!CanKeyElement<bool>);
static_assert(CanKeyComponent<int>);
static_assert(!CanKeyComponent<bool>);

// component<> copies its props into every constructed component, so move-only
// props are rejected by both overloads.
template <typename Props>
concept CanBuildComponent = requires(Node (*render_function)(Props)) {
  component<Props>(render_function, Props{});
};

template <typename Props>
concept CanBuildKeyedComponent = requires(Node (*render_function)(Props)) {
  component<Props>(render_function, Props{}, 7);
};

static_assert(CanBuildComponent<BuilderComponentProps>);
static_assert(CanBuildKeyedComponent<BuilderComponentProps>);
static_assert(!CanBuildComponent<BuilderMoveOnlyProps>);
static_assert(!CanBuildKeyedComponent<BuilderMoveOnlyProps>);

TEST(Builder, BuildsButtonWithAttributeEventAndTextChild) {
  int invocation_count{0};
  const Node root = element("button")
                         .attribute("type", "button")
                         .event("click", [&invocation_count] { ++invocation_count; })
                         .child(text_node("Increment"))
                         .build();
  const auto* element_node = std::get_if<ElementNode>(&root);
  ASSERT_NE(element_node, nullptr);
  EXPECT_EQ(element_node->tag_name, "button");
  ASSERT_EQ(element_node->attributes.size(), 1);
  EXPECT_EQ(element_node->attributes.front(), (Attribute{"type", std::string{"button"}}));
  ASSERT_EQ(element_node->event_bindings.size(), 1);
  EXPECT_EQ(element_node->event_bindings.front().event_name, "click");
  EXPECT_FALSE(element_node->event_bindings.front().passive);
  EXPECT_TRUE(std::holds_alternative<std::function<void()>>(
      element_node->event_bindings.front().handler));
  ASSERT_EQ(element_node->children.size(), 1);
  const auto* text_node_value = std::get_if<TextNode>(&element_node->children.front());
  ASSERT_NE(text_node_value, nullptr);
  EXPECT_EQ(text_node_value->text_content, "Increment");
  Event builder_event{};
  invoke_handler(element_node->event_bindings.front().handler, builder_event);
  EXPECT_EQ(invocation_count, 1);
}

TEST(Builder, ConvertsIntegerAttributeValueToString) {
  const Node root = element("div").attribute("data-count", 42).build();
  const auto* element_node = std::get_if<ElementNode>(&root);
  ASSERT_NE(element_node, nullptr);
  ASSERT_EQ(element_node->attributes.size(), 1);
  EXPECT_EQ(element_node->attributes.front().value, std::optional<std::string>{"42"});
}

TEST(Builder, BooleanAttributeRecordsOnlyWhenPresent) {
  const Node absent_root = element("input").boolean_attribute("disabled", false).build();
  const auto* absent_element = std::get_if<ElementNode>(&absent_root);
  ASSERT_NE(absent_element, nullptr);
  EXPECT_TRUE(absent_element->attributes.empty());

  const Node present_root = element("input").boolean_attribute("disabled", true).build();
  const auto* present_element = std::get_if<ElementNode>(&present_root);
  ASSERT_NE(present_element, nullptr);
  ASSERT_EQ(present_element->attributes.size(), 1);
  EXPECT_EQ(present_element->attributes.front(), (Attribute{"disabled", std::nullopt}));
}

TEST(Builder, EventHandlerReceivesEventAndPassiveFlag) {
  std::optional<std::string> received_target_value;
  const Node root = element("input")
                         .event("input", [&received_target_value](Event event) {
                           received_target_value = event.target_value();
                         }, true)
                         .build();
  const auto* element_node = std::get_if<ElementNode>(&root);
  ASSERT_NE(element_node, nullptr);
  ASSERT_EQ(element_node->event_bindings.size(), 1);
  EXPECT_TRUE(element_node->event_bindings.front().passive);
  EXPECT_TRUE(std::holds_alternative<std::function<void(Event&)>>(
      element_node->event_bindings.front().handler));
  Event builder_event{std::string{"typed"}};
  invoke_handler(element_node->event_bindings.front().handler, builder_event);
  EXPECT_EQ(received_target_value, std::optional<std::string>{"typed"});
}

TEST(Builder, SetsKey) {
  const Node root = element("li").key("row-1").build();
  const auto* element_node = std::get_if<ElementNode>(&root);
  ASSERT_NE(element_node, nullptr);
  EXPECT_EQ(element_node->key, std::optional<std::string>{"row-1"});
}

TEST(Builder, ConvertsIntegerKeyToString) {
  const Node root = element("li").key(42).build();
  const auto* element_node = std::get_if<ElementNode>(&root);
  ASSERT_NE(element_node, nullptr);
  EXPECT_EQ(element_node->key, std::optional<std::string>{"42"});
}

TEST(Builder, ProvideStoresTypeErasedValueAndChildren) {
  const Node root = provide_value<int>(42, {text_node("x")});
  const auto* context_node = std::get_if<ContextNode>(&root);
  ASSERT_NE(context_node, nullptr);
  EXPECT_EQ(context_node->value_type, typeid(int));
  EXPECT_EQ(*static_cast<const int*>(context_node->value_storage.get()), 42);
  ASSERT_EQ(context_node->children.size(), 1);
  const auto* text_node_value = std::get_if<TextNode>(&context_node->children.front());
  ASSERT_NE(text_node_value, nullptr);
  EXPECT_EQ(text_node_value->text_content, "x");
}

TEST(Builder, ElementFactoryPassesNamespaceUri) {
  const Node root = element("svg", "http://www.w3.org/2000/svg").build();
  const auto* element_node = std::get_if<ElementNode>(&root);
  ASSERT_NE(element_node, nullptr);
  EXPECT_EQ(element_node->namespace_uri,
            std::optional<std::string>{"http://www.w3.org/2000/svg"});
}

TEST(Builder, ChildrenPreserveCallOrder) {
  const Node root = element("div").child(text_node("first")).child(text_node("second")).build();
  const auto* element_node = std::get_if<ElementNode>(&root);
  ASSERT_NE(element_node, nullptr);
  ASSERT_EQ(element_node->children.size(), 2);
  const auto* first_child = std::get_if<TextNode>(&element_node->children.front());
  const auto* second_child = std::get_if<TextNode>(&element_node->children.back());
  ASSERT_NE(first_child, nullptr);
  ASSERT_NE(second_child, nullptr);
  EXPECT_EQ(first_child->text_content, "first");
  EXPECT_EQ(second_child->text_content, "second");
}

TEST(Builder, ConvertsFloatingPointAndStringAttributeValuesToString) {
  const Node root = element("div").attribute("data-ratio", 1.5).attribute("data-name", std::string{"graft"}).build();
  const auto* element_node = std::get_if<ElementNode>(&root);
  ASSERT_NE(element_node, nullptr);
  ASSERT_EQ(element_node->attributes.size(), 2);
  EXPECT_EQ(element_node->attributes.at(0).value, std::optional<std::string>{"1.500000"});
  EXPECT_EQ(element_node->attributes.at(1).value, std::optional<std::string>{"graft"});
}

TEST(Builder, FragmentCollectsChildrenInOrder) {
  const Node root = fragment({text_node("a"), element("p").child(text_node("b")).build()});
  const auto* fragment_node = std::get_if<FragmentNode>(&root);
  ASSERT_NE(fragment_node, nullptr);
  ASSERT_EQ(fragment_node->children.size(), 2);
  const auto* first = std::get_if<TextNode>(&fragment_node->children[0]);
  ASSERT_NE(first, nullptr);
  EXPECT_EQ(first->text_content, "a");
  const auto* second = std::get_if<ElementNode>(&fragment_node->children[1]);
  ASSERT_NE(second, nullptr);
  EXPECT_EQ(second->tag_name, "p");
}

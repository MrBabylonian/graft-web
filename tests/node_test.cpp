#include <gtest/gtest.h>

#include "graft/node.hpp"

using namespace graft;

TEST(Node, ElementNodeCarriesAttributeAndTextChild) {
  Node root = ElementNode{
      .tag_name = "button",
      .namespace_uri = std::nullopt,
      .attributes = {Attribute{"type", std::string{"button"}}},
      .event_bindings = {},
      .children = {TextNode{"Increment"}},
  };
  const auto* element_node = std::get_if<ElementNode>(&root);
  ASSERT_NE(element_node, nullptr);
  EXPECT_EQ(element_node->tag_name, "button");
  ASSERT_EQ(element_node->attributes.size(), 1);
  EXPECT_EQ(element_node->attributes.front().name, "type");
  ASSERT_EQ(element_node->children.size(), 1);
  const auto* text_node = std::get_if<TextNode>(&element_node->children.front());
  ASSERT_NE(text_node, nullptr);
  EXPECT_EQ(text_node->text_content, "Increment");
}

TEST(Node, AttributeWithoutValueMarksBooleanPresence) {
  const Attribute disabled_attribute{"disabled", std::nullopt};
  EXPECT_EQ(disabled_attribute.name, "disabled");
  EXPECT_FALSE(disabled_attribute.value.has_value());
}

TEST(Node, ElementNodeKeyDefaultsToAbsent) {
  ElementNode element_node{.tag_name = "div"};
  EXPECT_FALSE(element_node.key.has_value());
}

TEST(Node, ContextNodeHoldsTypeErasedValueAndChildren) {
  Node root = ContextNode{
      .value_type = typeid(int),
      .value_storage = std::make_shared<int>(42),
      .children = {TextNode{"child"}},
  };
  const auto* context_node = std::get_if<ContextNode>(&root);
  ASSERT_NE(context_node, nullptr);
  EXPECT_EQ(context_node->value_type, typeid(int));
  EXPECT_EQ(*static_cast<const int*>(context_node->value_storage.get()), 42);
  ASSERT_EQ(context_node->children.size(), 1);
}

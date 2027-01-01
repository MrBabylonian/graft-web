#include <gtest/gtest.h>

#include "fake_dom.hpp"
#include "graft/dom.hpp"

using namespace graft;

TEST(FakeDom, CreatesElementAndText) {
  test::FakeDom fake_dom;
  const auto element_result = fake_dom.create_element("div", std::nullopt);
  const auto text_result = fake_dom.create_text("hello");
  ASSERT_TRUE(element_result.has_value());
  ASSERT_TRUE(text_result.has_value());
  EXPECT_EQ(fake_dom.find_node(*element_result)->tag_name, "div");
  EXPECT_EQ(fake_dom.find_node(*text_result)->text_content, "hello");
  EXPECT_TRUE(fake_dom.find_node(*text_result)->is_text);
}

TEST(FakeDom, SetsAndRemovesBooleanAttributesByPresence) {
  test::FakeDom fake_dom;
  const auto button_result = fake_dom.create_element("button", std::nullopt);
  ASSERT_TRUE(button_result.has_value());
  ASSERT_TRUE(fake_dom.set_boolean_attribute(*button_result, "disabled", true));
  EXPECT_TRUE(fake_dom.find_node(*button_result)->attributes.contains("disabled"));
  ASSERT_TRUE(fake_dom.set_boolean_attribute(*button_result, "disabled", false));
  EXPECT_FALSE(fake_dom.find_node(*button_result)->attributes.contains("disabled"));
}

TEST(FakeDom, AppendsChildAndReportsMissingNode) {
  test::FakeDom fake_dom;
  const auto parent_result = fake_dom.create_element("div", std::nullopt);
  const auto child_result = fake_dom.create_element("span", std::nullopt);
  ASSERT_TRUE(parent_result.has_value());
  ASSERT_TRUE(child_result.has_value());
  ASSERT_TRUE(fake_dom.append_child(*parent_result, *child_result));
  EXPECT_EQ(fake_dom.find_node(*parent_result)->child_ids, std::vector<DomNodeId>{*child_result});
  const auto missing_result = fake_dom.append_child(DomNodeId{9999}, *child_result);
  ASSERT_FALSE(missing_result.has_value());
  EXPECT_EQ(missing_result.error().kind(), DomErrorKind::NodeNotFound);
}

TEST(FakeDom, RecordsPassiveFlagAndRemoveDetachesListener) {
  test::FakeDom fake_dom;
  const auto root_result = fake_dom.create_element("div", std::nullopt);
  ASSERT_TRUE(root_result.has_value());
  const DomNodeId root = *root_result;

  // A passive attach is recorded; the default is non-passive.
  ASSERT_TRUE(fake_dom.set_event_listener(root, "wheel", [](const std::vector<DomNodeId>&,
                                                            EventData) { return EventOutcome{}; },
                                          true)
                  .has_value());
  const test::FakeDom::FakeNode* node = fake_dom.find_node(root);
  ASSERT_NE(node, nullptr);
  EXPECT_TRUE(fake_dom.has_listener(root, "wheel"));
  EXPECT_EQ(fake_dom.listener_is_passive(root, "wheel"), std::optional<bool>{true});
  EXPECT_EQ(node->listener_types.size(), node->listeners.size());
  EXPECT_EQ(node->listener_types.size(), node->listener_passive.size());

  // Replacement updates the recorded flag without adding a second type.
  ASSERT_TRUE(fake_dom.set_event_listener(root, "wheel",
                                          [](const std::vector<DomNodeId>&, EventData) {
                                            return EventOutcome{};
                                          })
                  .has_value());
  EXPECT_EQ(fake_dom.listener_is_passive(root, "wheel"), std::optional<bool>{false});
  EXPECT_EQ(node->listener_types, std::vector<std::string>{"wheel"});
  EXPECT_EQ(node->listener_types.size(), node->listeners.size());
  EXPECT_EQ(node->listener_types.size(), node->listener_passive.size());

  // Removal detaches and clears every listener record; removing again
  // is a no-op.
  ASSERT_TRUE(fake_dom.remove_event_listener(root, "wheel").has_value());
  EXPECT_FALSE(fake_dom.has_listener(root, "wheel"));
  EXPECT_EQ(fake_dom.listener_is_passive(root, "wheel"), std::nullopt);
  EXPECT_TRUE(node->listener_types.empty());
  EXPECT_TRUE(node->listeners.empty());
  EXPECT_TRUE(node->listener_passive.empty());
  ASSERT_TRUE(fake_dom.remove_event_listener(root, "wheel").has_value());

  // Unknown nodes are errors on both calls.
  EXPECT_FALSE(fake_dom.set_event_listener(DomNodeId{9999}, "click",
                                           [](const std::vector<DomNodeId>&, EventData) {
                                             return EventOutcome{};
                                           })
                   .has_value());
  const auto missing_remove = fake_dom.remove_event_listener(DomNodeId{9999}, "click");
  ASSERT_FALSE(missing_remove.has_value());
  EXPECT_EQ(missing_remove.error().kind(), DomErrorKind::NodeNotFound);
  // The unknown-node removal is recorded like every other rejection.
  EXPECT_EQ(fake_dom.rejected_calls().back(), std::string{"node not found"});
}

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

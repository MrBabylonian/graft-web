#include <gtest/gtest.h>

#include "graft/event.hpp"

using namespace graft;

TEST(EventHandler, NoArgHandlerIsInvokedWithoutEvent) {
  int invocation_count{0};
  const EventHandler handler = make_handler([&invocation_count] { ++invocation_count; });
  Event ignored_event{std::string{"ignored"}};
  invoke_handler(handler, ignored_event);
  EXPECT_EQ(invocation_count, 1);
}

TEST(EventHandler, EventHandlerReceivesTargetValue) {
  std::optional<std::string> received_target_value;
  const EventHandler handler = make_handler(
      [&received_target_value](Event event) { received_target_value = event.target_value(); });
  Event typed_event{std::string{"typed value"}};
  invoke_handler(handler, typed_event);
  EXPECT_EQ(received_target_value, std::optional<std::string>{"typed value"});
}

TEST(EventHandler, EventHandlerCanPreventDefaultAndStopPropagation) {
  Event stored_event;
  const EventHandler handler = make_handler([&stored_event](Event event) {
    event.prevent_default();
    event.stop_propagation();
    stored_event = event;
  });
  Event x_event{std::string{"x"}};
  invoke_handler(handler, x_event);
  EXPECT_TRUE(stored_event.is_default_prevented());
  EXPECT_TRUE(stored_event.is_propagation_stopped());
}

TEST(EventData, DefaultEventHasAbsentOptionalFields) {
  const Event event;
  EXPECT_FALSE(event.target_value().has_value());
  EXPECT_FALSE(event.key().has_value());
  EXPECT_FALSE(event.code().has_value());
  EXPECT_FALSE(event.is_repeat());
  EXPECT_FALSE(event.is_ctrl_pressed());
  EXPECT_FALSE(event.is_shift_pressed());
  EXPECT_FALSE(event.is_alt_pressed());
  EXPECT_FALSE(event.is_meta_pressed());
  EXPECT_FALSE(event.client_x().has_value());
  EXPECT_FALSE(event.client_y().has_value());
  EXPECT_FALSE(event.page_x().has_value());
  EXPECT_FALSE(event.page_y().has_value());
  EXPECT_FALSE(event.button().has_value());
  EXPECT_FALSE(event.buttons().has_value());
  EXPECT_FALSE(event.checked().has_value());
  EXPECT_FALSE(event.selected().has_value());
  EXPECT_FALSE(event.selected_index().has_value());
  EXPECT_TRUE(event.files().empty());
}

TEST(EventData, EventCarriesAllFields) {
  EventData event_data;
  event_data.target_value = "beta";
  event_data.key = "A";
  event_data.code = "KeyA";
  event_data.repeat = true;
  event_data.ctrl_pressed = true;
  event_data.shift_pressed = true;
  event_data.alt_pressed = true;
  event_data.meta_pressed = true;
  event_data.client_x = 12.5;
  event_data.client_y = 34.5;
  event_data.page_x = 112.5;
  event_data.page_y = 134.5;
  event_data.button = 2;
  event_data.buttons = 6u;
  event_data.checked = true;
  event_data.selected = true;
  event_data.selected_index = 1;
  event_data.files = {"a.txt", "b.txt"};

  const auto expect_all_fields = [](const Event& carried) {
    EXPECT_EQ(carried.target_value(), std::optional<std::string>{"beta"});
    EXPECT_EQ(carried.key(), std::optional<std::string>{"A"});
    EXPECT_EQ(carried.code(), std::optional<std::string>{"KeyA"});
    EXPECT_TRUE(carried.is_repeat());
    EXPECT_TRUE(carried.is_ctrl_pressed());
    EXPECT_TRUE(carried.is_shift_pressed());
    EXPECT_TRUE(carried.is_alt_pressed());
    EXPECT_TRUE(carried.is_meta_pressed());
    EXPECT_EQ(carried.client_x(), std::optional<double>{12.5});
    EXPECT_EQ(carried.client_y(), std::optional<double>{34.5});
    EXPECT_EQ(carried.page_x(), std::optional<double>{112.5});
    EXPECT_EQ(carried.page_y(), std::optional<double>{134.5});
    EXPECT_EQ(carried.button(), std::optional<int>{2});
    EXPECT_EQ(carried.buttons(), std::optional<std::uint32_t>{6u});
    EXPECT_EQ(carried.checked(), std::optional<bool>{true});
    EXPECT_EQ(carried.selected(), std::optional<bool>{true});
    EXPECT_EQ(carried.selected_index(), std::optional<int>{1});
    EXPECT_EQ(carried.files(), (std::vector<std::string>{"a.txt", "b.txt"}));
  };

  const Event event{event_data};
  expect_all_fields(event);

  const Event copy = event;
  expect_all_fields(copy);

  Event movable = event;
  const Event moved{std::move(movable)};
  expect_all_fields(moved);

  const Event event_from_moved_data{std::move(event_data)};
  expect_all_fields(event_from_moved_data);
  EXPECT_TRUE(event_data.files.empty());
}

TEST(EventData, LegacyTargetValueConstructorKeepsBehaviour) {
  const Event event{std::optional<std::string>{"typed value"}};
  EXPECT_EQ(event.target_value(), std::optional<std::string>{"typed value"});
  EXPECT_FALSE(event.key().has_value());
  EXPECT_FALSE(event.code().has_value());
  EXPECT_FALSE(event.is_repeat());
  EXPECT_FALSE(event.is_ctrl_pressed());
  EXPECT_FALSE(event.is_shift_pressed());
  EXPECT_FALSE(event.is_alt_pressed());
  EXPECT_FALSE(event.is_meta_pressed());
  EXPECT_FALSE(event.client_x().has_value());
  EXPECT_FALSE(event.client_y().has_value());
  EXPECT_FALSE(event.page_x().has_value());
  EXPECT_FALSE(event.page_y().has_value());
  EXPECT_FALSE(event.button().has_value());
  EXPECT_FALSE(event.buttons().has_value());
  EXPECT_FALSE(event.checked().has_value());
  EXPECT_FALSE(event.selected().has_value());
  EXPECT_FALSE(event.selected_index().has_value());
  EXPECT_TRUE(event.files().empty());

  const Event absent{std::nullopt};
  EXPECT_FALSE(absent.target_value().has_value());
}

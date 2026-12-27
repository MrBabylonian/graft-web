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

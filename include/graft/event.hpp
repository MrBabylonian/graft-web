#pragma once

#include <functional>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>

namespace graft {

// Data extracted from one dispatched event, available only
// during handler invocation. The browser layer constructs it
// from the underlying DOM event; the fake Dom in tests
// constructs it directly.
class Event {
 public:
  Event() = default;
  explicit Event(std::optional<std::string> target_value)
      : target_value_(std::move(target_value)) {}

  [[nodiscard]] const std::optional<std::string>& target_value() const noexcept {
    return target_value_;
  }

  void prevent_default() noexcept { default_prevented_ = true; }
  [[nodiscard]] bool is_default_prevented() const noexcept { return default_prevented_; }

  void stop_propagation() noexcept { propagation_stopped_ = true; }
  [[nodiscard]] bool is_propagation_stopped() const noexcept { return propagation_stopped_; }

 private:
  std::optional<std::string> target_value_;
  bool default_prevented_{false};
  bool propagation_stopped_{false};
};

// What the handlers of an event asked of the dom event.
struct EventOutcome {
  bool prevents_default{false};
  bool stops_propagation{false};
};

// A handler in either accepted shape: no-arg (common case) or
// event-taking (opt-in when event data is needed). The event-taking
// form takes an lvalue reference so mutations (prevent_default,
// stop_propagation) propagate back to the dispatcher.
using EventHandler = std::variant<std::function<void()>, std::function<void(Event&)>>;

// A handler in either accepted shape: no-arg or event-taking.
template <typename HandlerCallable>
concept EventHandlerCallable =
    std::invocable<HandlerCallable, Event&> || std::invocable<HandlerCallable>;

// Detects the handler shape once, at markup-build time. The
// branch that does not apply is discarded by if constexpr.
template <EventHandlerCallable HandlerCallable>
EventHandler make_handler(HandlerCallable&& handler_callable) {
  if constexpr (std::invocable<HandlerCallable, Event&>) {
    return EventHandler{std::function<void(Event&)>(std::forward<HandlerCallable>(handler_callable))};
  } else if constexpr (std::invocable<HandlerCallable>) {
    return EventHandler{std::function<void()>(std::forward<HandlerCallable>(handler_callable))};
  } else {
    static_assert(std::false_type{}, "handler must be callable as void() or void(Event&)");
  }
}

inline void invoke_handler(const EventHandler& handler, Event& event) {
  std::visit(
      [&event](const auto& callable) {
        if constexpr (std::is_invocable_v<std::decay_t<decltype(callable)>, Event&>) {
          callable(event);
        } else {
          callable();
        }
      },
      handler);
}

}  // namespace graft

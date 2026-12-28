#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace graft {

// Every field a dispatched event can carry, as plain values. A Dom
// implementation fills what the underlying event has; anything it
// does not provide stays empty, false, or an empty list.
struct EventData {
  std::optional<std::string> target_value;
  std::optional<std::string> key;
  std::optional<std::string> code;
  bool repeat{false};
  bool ctrl_pressed{false};
  bool shift_pressed{false};
  bool alt_pressed{false};
  bool meta_pressed{false};
  std::optional<double> client_x;
  std::optional<double> client_y;
  std::optional<double> page_x;
  std::optional<double> page_y;
  std::optional<int> button;
  std::optional<std::uint32_t> buttons;
  std::optional<bool> checked;
  std::optional<bool> selected;
  std::optional<int> selected_index;
  std::vector<std::string> files;
};

// Data extracted from one dispatched event, available only
// during handler invocation. The browser layer constructs it
// from the underlying DOM event; the fake Dom in tests
// constructs it directly.
class Event {
 public:
  Event() = default;
  explicit Event(std::optional<std::string> target_value)
      : event_data_{.target_value = std::move(target_value)} {}
  explicit Event(EventData event_data) : event_data_{std::move(event_data)} {}

  [[nodiscard]] const std::optional<std::string>& target_value() const noexcept {
    return event_data_.target_value;
  }
  [[nodiscard]] const std::optional<std::string>& key() const noexcept { return event_data_.key; }
  [[nodiscard]] const std::optional<std::string>& code() const noexcept { return event_data_.code; }
  [[nodiscard]] bool is_repeat() const noexcept { return event_data_.repeat; }
  [[nodiscard]] bool is_ctrl_pressed() const noexcept { return event_data_.ctrl_pressed; }
  [[nodiscard]] bool is_shift_pressed() const noexcept { return event_data_.shift_pressed; }
  [[nodiscard]] bool is_alt_pressed() const noexcept { return event_data_.alt_pressed; }
  [[nodiscard]] bool is_meta_pressed() const noexcept { return event_data_.meta_pressed; }
  [[nodiscard]] const std::optional<double>& client_x() const noexcept {
    return event_data_.client_x;
  }
  [[nodiscard]] const std::optional<double>& client_y() const noexcept {
    return event_data_.client_y;
  }
  [[nodiscard]] const std::optional<double>& page_x() const noexcept { return event_data_.page_x; }
  [[nodiscard]] const std::optional<double>& page_y() const noexcept { return event_data_.page_y; }
  [[nodiscard]] const std::optional<int>& button() const noexcept { return event_data_.button; }
  [[nodiscard]] const std::optional<std::uint32_t>& buttons() const noexcept {
    return event_data_.buttons;
  }
  [[nodiscard]] const std::optional<bool>& checked() const noexcept { return event_data_.checked; }
  [[nodiscard]] const std::optional<bool>& selected() const noexcept {
    return event_data_.selected;
  }
  [[nodiscard]] const std::optional<int>& selected_index() const noexcept {
    return event_data_.selected_index;
  }
  [[nodiscard]] const std::vector<std::string>& files() const noexcept { return event_data_.files; }

  void prevent_default() noexcept { default_prevented_ = true; }
  [[nodiscard]] bool is_default_prevented() const noexcept { return default_prevented_; }

  void stop_propagation() noexcept { propagation_stopped_ = true; }
  [[nodiscard]] bool is_propagation_stopped() const noexcept { return propagation_stopped_; }

 private:
  EventData event_data_;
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

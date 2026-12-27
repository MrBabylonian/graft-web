#pragma once

#include <cstddef>
#include <functional>
#include <memory>
#include <utility>

#include "graft/scope.hpp"

namespace graft {

// Storage shared by every handle to one piece of component
// state. on_change schedules the owning component's re-render.
template <typename StateValue>
struct StateCell {
  explicit StateCell(StateValue value) : value(std::move(value)) {}

  StateValue value;
  std::function<void()> on_change;
};

// Copyable state handle for use_state. Copies share one cell, so
// capturing a handle by value in an event handler updates the
// component's state; capturing by reference is a bug.
template <typename StateValue>
class State {
 public:
  State() = default;

  explicit State(std::shared_ptr<StateCell<StateValue>> cell) : cell_(std::move(cell)) {}

  // Replaces the value and schedules a re-render of the owning
  // component. Every handle to the same cell shares that render.
  // Const because the handle is a reference to shared cell state:
  // a const handle still owns a way to mutate the cell.
  void set(StateValue value) const {
    if (cell_) {
      cell_->value = std::move(value);
      if (cell_->on_change) {
        cell_->on_change();
      }
    }
  }

  // True once the handle refers to a live cell (i.e. use_state
  // has run for this component).
  [[nodiscard]] bool bound() const { return cell_ != nullptr; }

  [[nodiscard]] const StateValue& get() const { return cell_->value; }

 private:
  std::shared_ptr<StateCell<StateValue>> cell_;
};

// Reads the scope of the component currently rendering. Valid
// only during a component's render; outside it this asserts.
inline ComponentScope& current_scope() { return ComponentScope::current(); }

// Allocates state storage and binds it to the currently rendering
// component for re-render scheduling. The first render creates
// the cell; later renders return the existing handle. Hook order
// must be stable across re-renders.
template <typename StateValue>
State<StateValue> use_state(StateValue initial_value) {
  ComponentScope& scope = current_scope();
  return scope.use_hook<State<StateValue>>(
      scope.next_hook_index(), [&initial_value, &scope] {
        auto cell = std::make_shared<StateCell<StateValue>>(std::move(initial_value));
        cell->on_change = scope.rerender_trigger();
        return State<StateValue>{std::move(cell)};
      });
}

}  // namespace graft
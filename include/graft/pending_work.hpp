#pragma once

#include <atomic>
#include <cstddef>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace graft {

// Work a component waits for: until it is complete, the nearest
// Suspense boundary above the component shows its fallback. Copies
// share one identity and one state, so the component, the boundary
// and the code doing the work can each hold one.
class PendingWork {
 public:
  // A new piece of work, not yet complete.
  PendingWork() : state_{std::make_shared<State>()} {}

  [[nodiscard]] bool is_complete() const noexcept { return state_->is_complete; }
  [[nodiscard]] std::size_t id() const noexcept { return state_->id; }

  // Marks the work done and runs the listeners. Does nothing the
  // second time. Whoever does the work has to call this: a boundary
  // waits for as long as it is not called.
  void complete() const;

  // Runs listener once when the work completes; immediately when it
  // already has.
  void on_complete(std::function<void()> listener) const;

  [[nodiscard]] bool operator==(const PendingWork& other) const noexcept {
    return state_->id == other.state_->id;
  }

 private:
  struct State {
    static std::size_t next_id() {
      static std::atomic<std::size_t> issued{1};
      return issued.fetch_add(1);
    }

    std::size_t id{next_id()};
    bool is_complete{false};
    std::vector<std::function<void()>> listeners;
  };

  std::shared_ptr<State> state_;
};

inline void PendingWork::on_complete(std::function<void()> listener) const {
  if (state_->is_complete) {
    listener();
    return;
  }
  state_->listeners.push_back(std::move(listener));
}

inline void PendingWork::complete() const {
  if (state_->is_complete) {
    return;
  }
  state_->is_complete = true;
  // A listener may add or run more work; take the list first so the
  // loop does not follow changes to it.
  const std::vector<std::function<void()>> listeners = std::exchange(state_->listeners, {});
  for (const std::function<void()>& listener : listeners) {
    listener();
  }
}

}  // namespace graft

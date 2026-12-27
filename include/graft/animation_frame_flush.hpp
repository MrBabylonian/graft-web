#pragma once

#include <emscripten/html5.h>

#include <functional>
#include <utility>

#include "graft/failure_reporter.hpp"
#include "graft/scheduler.hpp"

namespace graft {

// Hands queued work to the browser's paint cycle: one flush per
// animation frame, so a burst of state changes re-renders once.
// Install it with Scheduler::instance().set_flush_strategy and keep
// it alive for the page's lifetime.
class AnimationFrameFlushStrategy final : public FlushStrategy {
 public:
  void schedule(std::function<void()> start_task) override {
    if (frame_requested_) {
      return;
    }
    frame_requested_ = true;
    start_task_ = std::move(start_task);
    emscripten_request_animation_frame(
        +[](double, void* user_data) {
          auto* self = static_cast<AnimationFrameFlushStrategy*>(user_data);
          self->frame_requested_ = false;
          run_or_abort(self->start_task_);
          return true;
        },
        this);
  }

 private:
  bool frame_requested_{false};
  std::function<void()> start_task_;
};

}  // namespace graft

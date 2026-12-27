#pragma once

#include <functional>

#include "graft/scheduler.hpp"

namespace graft::test {

// Queues the drain trigger instead of running it, so several state
// changes collapse into one flush that the test starts through
// run_pending(). Installs itself as the scheduler's strategy for as
// long as it lives, and restores the default when it goes, so a test
// that fails early cannot leave the scheduler pointing at a dead one.
class QueuedFlushStrategy final : public FlushStrategy {
 public:
  QueuedFlushStrategy() { Scheduler::instance().set_flush_strategy(this); }
  ~QueuedFlushStrategy() override { Scheduler::instance().set_flush_strategy(nullptr); }

  QueuedFlushStrategy(const QueuedFlushStrategy&) = delete;
  QueuedFlushStrategy& operator=(const QueuedFlushStrategy&) = delete;

  void schedule(std::function<void()> start_task) override { pending_task_ = std::move(start_task); }

  void run_pending() {
    if (pending_task_) {
      auto task = std::move(pending_task_);
      pending_task_ = nullptr;
      task();
    }
  }

 private:
  std::function<void()> pending_task_;
};

}  // namespace graft::test

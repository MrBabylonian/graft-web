#include "graft/scheduler.hpp"

#include <utility>

namespace graft {

void ImmediateFlushStrategy::schedule(std::function<void()> start_task) {
  start_task();
}

Scheduler& Scheduler::instance() {
  // Never destroyed: an app held in a static is torn down while the
  // program exits, and its teardown still reaches the scheduler.
  static Scheduler& scheduler = *std::make_unique<Scheduler>().release();
  return scheduler;
}

void Scheduler::push(ScheduledTaskPtr task) {
  queued_tasks_.push_back(std::move(task));
  if (hold_count_ == 0) {
    start_queued_tasks();
  }
}

void Scheduler::release_hold(bool may_start) {
  if (--hold_count_ == 0 && may_start && !queued_tasks_.empty()) {
    start_queued_tasks();
  }
}

void Scheduler::start_queued_tasks() {
  ImmediateFlushStrategy immediate_strategy;
  FlushStrategy& strategy = flush_strategy_ ? *flush_strategy_ : static_cast<FlushStrategy&>(immediate_strategy);
  strategy.schedule([this] { flush(); });
}

void Scheduler::flush() {
  if (is_flushing_ || hold_count_ > 0) {
    return;
  }
  // Cleared however the drain ends, so a task that throws does not
  // leave the scheduler stuck.
  struct FlushingMark {
    explicit FlushingMark(bool& flag) : is_flushing{flag} { is_flushing = true; }
    ~FlushingMark() { is_flushing = false; }
    bool& is_flushing;
  } mark{is_flushing_};
  run_drain_loop();
}

void Scheduler::set_flush_strategy(FlushStrategy* strategy) noexcept {
  flush_strategy_ = strategy;
}

void Scheduler::run_drain_loop() {
  while (!queued_tasks_.empty()) {
    // Taken off one at a time, so the tasks behind one that throws
    // are still queued for the next flush.
    const ScheduledTaskPtr task = std::move(queued_tasks_.front());
    queued_tasks_.pop_front();
    task->run();
  }
}

}  // namespace graft
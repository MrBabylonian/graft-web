#pragma once

#include <cstddef>
#include <deque>
#include <exception>
#include <functional>
#include <memory>

namespace graft {

// A unit of deferred scheduler work.
class ScheduledTask {
 public:
  virtual ~ScheduledTask() = default;
  virtual void run() = 0;
};

using ScheduledTaskPtr = std::unique_ptr<ScheduledTask>;

// Chooses when queued work runs. The native and browser builds
// run work as soon as it is queued; a host that wants to batch
// (one frame per paint, say) schedules the first task itself and
// drains the queue from there.
class FlushStrategy {
 public:
  virtual ~FlushStrategy() = default;
  virtual void schedule(std::function<void()> start_task) = 0;
};

// Runs work as soon as it is queued. Component renders triggered
// from a handler then complete synchronously, which keeps the
// native tests deterministic without exposing internals.
class ImmediateFlushStrategy final : public FlushStrategy {
 public:
  void schedule(std::function<void()> start_task) override;
};

// The global task queue and its flush trigger. One instance backs
// the process; tests can install their own strategy.
class Scheduler {
 public:
  // While a Hold lives, queued work waits; the last one to go
  // starts it. Held around work a re-render must not interrupt: a
  // mount, a reconcile, an event dispatch.
  class [[nodiscard]] Hold {
   public:
    Hold() { ++instance().hold_count_; }
    // Not noexcept: the work it starts runs components, and what they
    // throw goes to whoever started the work. While an exception is
    // on its way out, the work stays queued instead.
    ~Hold() noexcept(false) { instance().release_hold(std::uncaught_exceptions() == 0); }

    Hold(const Hold&) = delete;
    Hold& operator=(const Hold&) = delete;
  };

  [[nodiscard]] static Scheduler& instance();

  // Queues work and, unless it is held, hands the drain trigger to
  // the strategy. Tasks added from inside a run join the current
  // drain, so work spawned by a render still completes before the
  // flush returns.
  void push(ScheduledTaskPtr task);

  // Runs every queued task, following newly queued work to
  // quiescence. Does nothing while held, or when re-entered: the
  // outermost drain already covers everything queued while it runs.
  void flush();

  void set_flush_strategy(FlushStrategy* strategy) noexcept;

 private:
  void release_hold(bool may_start);
  void start_queued_tasks();
  void run_drain_loop();

  std::size_t hold_count_{0};
  bool is_flushing_{false};
  FlushStrategy* flush_strategy_{nullptr};
  std::deque<ScheduledTaskPtr> queued_tasks_;
};

}  // namespace graft
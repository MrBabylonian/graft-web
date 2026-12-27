#include "graft/scope.hpp"

#include <cassert>
#include <memory>
#include <utility>
#include <vector>

#include "graft/hooks.hpp"
#include "graft/failure_reporter.hpp"
#include "graft/scheduler.hpp"

namespace graft {

namespace {

// The components rendering on this thread, innermost last. Hooks
// read the last entry.
std::vector<ComponentScope*>& render_stack() {
  thread_local std::vector<ComponentScope*> stack;
  return stack;
}

}  // namespace

ComponentScope& ComponentScope::current() {
  std::vector<ComponentScope*>& stack = render_stack();
  assert(!stack.empty() && "hook called outside a component render");
  return *stack.back();
}

// A queued step holds the scope only weakly: a position removed
// before the flush drops its pending work with it.
struct ComponentScope::ScopeTask final : ScheduledTask {
  ScopeTask(ComponentScope& scope, void (ComponentScope::*step)())
      : scope{&scope}, scope_liveness{scope.liveness()}, step{step} {}

  void run() override {
    if (!scope_liveness.expired()) {
      (scope->*step)();
    }
  }

  ComponentScope* scope;
  std::weak_ptr<void> scope_liveness;
  void (ComponentScope::*step)();
};

void ComponentScope::schedule_effects() {
  if (effects_queued_ || effect_entries_.empty()) {
    return;
  }
  effects_queued_ = true;
  Scheduler::instance().push(std::make_unique<ScopeTask>(*this, &ComponentScope::run_effects));
}

void ComponentScope::schedule_rerender() {
  if (rerender_queued_) {
    return;
  }
  rerender_queued_ = true;
  Scheduler::instance().push(std::make_unique<ScopeTask>(*this, &ComponentScope::rerender));
}

void ComponentScope::rerender() {
  rerender_queued_ = false;
  if (rerender_callback_) {
    // A queued re-render has no caller to hand an error to.
    if (const auto result = rerender_callback_(*this); !result.has_value()) {
      FailureReporter::shared().report_recoverable("a re-render failed: " +
                                              result.error().message());
    }
  }
}

Node ComponentScope::render_without_effects() {
  begin_render();
  pending_work_.reset();
  render_stack().push_back(this);
  struct StackGuard {
    std::vector<ComponentScope*>& stack;
    ~StackGuard() { stack.pop_back(); }
  } stack_guard{render_stack()};
  return component_->render();
}

std::expected<Node, DomError> ComponentScope::render_pass() {
  Node rendered = render_without_effects();
  schedule_effects();
  return rendered;
}

void ComponentScope::run_effects() {
  effects_queued_ = false;
  // A render that ended suspended did not complete: it runs none.
  if (pending_work_.has_value()) {
    return;
  }
  // An effect may remove this component: the loop holds its own
  // reference to each entry and stops once the component is gone.
  const std::weak_ptr<void> alive = liveness();
  const std::vector<std::shared_ptr<EffectEntry>> entries = effect_entries_;
  for (const std::shared_ptr<EffectEntry>& entry : entries) {
    if (alive.expired()) {
      return;
    }
    entry->run();
  }
}

void ComponentScope::destroy_effects() {
  for (const std::shared_ptr<EffectEntry>& entry : effect_entries_) {
    entry->run_destructor();
  }
}

ComponentScope::~ComponentScope() {
  // The component counts as gone from here on, so a cleanup that
  // sets state does not render it again.
  liveness_.reset();
  destroy_effects();
}

}  // namespace graft

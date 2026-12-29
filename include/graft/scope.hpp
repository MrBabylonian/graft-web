#pragma once

#include <atomic>
#include <cstddef>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <type_traits>
#include <typeindex>
#include <typeinfo>
#include <utility>
#include <vector>

#include "graft/component.hpp"
#include "graft/error.hpp"
#include "graft/node.hpp"
#include "graft/scheduler.hpp"
#include "graft/pending_work.hpp"

namespace graft {

class Dom;
class EffectEntry;
struct RealizedNode;

// One type-erased context value from a context provider, carried
// by a component scope so lookup can reach it without copying the
// value.
struct ContextEntry {
  std::type_index value_type;
  // Must be non-null for a valid entry; lookup ignores malformed
  // entries whose storage is null rather than dereferencing them.
  std::shared_ptr<const void> value_storage;
};

[[nodiscard]] inline ContextEntry make_context_entry(const ContextNode& context_node) {
  return ContextEntry{context_node.value_type, context_node.value_storage};
}

// The value from the first valid entry whose type matches, or null.
[[nodiscard]] inline const void* find_context_entry_value(
    const std::vector<ContextEntry>& entries, std::type_index value_type) noexcept {
  for (const ContextEntry& entry : entries) {
    if (entry.value_type == value_type && entry.value_storage != nullptr) {
      return entry.value_storage.get();
    }
  }
  return nullptr;
}

// A component instance's runtime context: one per mounted
// component position. Owns the hook storage for the component's
// lifetime, its place in the mount tree, and the re-render
// scheduling. Function components reach it through use_state and
// friends.
class ComponentScope {
 public:
  ComponentScope(std::unique_ptr<ComponentBase> component,
                 std::function<std::expected<Node, DomError>(ComponentScope&)> rerender_callback)
      : component_{std::move(component)}, rerender_callback_{std::move(rerender_callback)} {}

  ~ComponentScope();

  [[nodiscard]] std::size_t scope_id() const noexcept { return scope_id_; }

  // Swaps in a freshly constructed component object while keeping
  // the hook storage: a parent re-rendering with new props hands
  // the child position its new closure this way.
  void replace_component(std::unique_ptr<ComponentBase> component) {
    component_ = std::move(component);
  }

  // Whether component is the one this position already runs, so the
  // hook storage belongs to it too.
  [[nodiscard]] bool is_same_component(const ComponentBase& component) const {
    return component_->identity() == component.identity();
  }

  // Expires when the scope is destroyed, so work queued for the
  // scope can tell it no longer exists.
  [[nodiscard]] std::weak_ptr<void> liveness() const noexcept { return liveness_; }

  // The scope of the component position this one is mounted
  // inside, or null for a root component. Set by the runtime
  // when the position mounts.
  [[nodiscard]] ComponentScope* parent() const noexcept { return parent_; }
  void set_parent(ComponentScope* parent) noexcept { parent_ = parent; }

  // The realized position this component owns, or null until the
  // runtime links it after mounting. The rerender callback uses it
  // to reconcile the fresh render into the dom. The type is
  // intentionally opaque here; realized_tree.hpp defines it.
  [[nodiscard]] graft::RealizedNode* realized() const noexcept { return realized_; }
  void set_realized(graft::RealizedNode* realized) noexcept { realized_ = realized; }

  // The Dom this component is mounted against, or null when
  // server-rendered. The runtime sets it before the first render.
  [[nodiscard]] Dom* dom() const noexcept { return dom_; }
  void set_dom(Dom* dom) noexcept { dom_ = dom; }

  // Allocates hook storage the first time a hook at this index
  // runs, then returns it. The construct callable is invoked to
  // produce the value. Hook order must be stable across
  // re-renders; positions past the end of the vector are new.
  // Finding another type in the slot throws std::logic_error:
  // reading it as this one would be memory misuse.
  template <typename HookValue>
  HookValue& use_hook(std::size_t hook_index, auto&& construct) {
    if (hook_slots_.size() <= hook_index) {
      hook_slots_.resize(hook_index + 1);
    }
    if (!hook_slots_[hook_index].value) {
      auto value = std::make_shared<HookValue>((construct)());
      hook_slots_[hook_index] = HookSlot{std::move(value), typeid(HookValue)};
    } else if (hook_slots_[hook_index].value_type != typeid(HookValue)) {
      throw std::logic_error{
          "a hook found another type in its slot: hooks must run in the same order on every "
          "render, and two components that share one closure type need different keys"};
    }
    return *static_cast<HookValue*>(hook_slots_[hook_index].value.get());
  }

  // Consumes one hook slot during a render. Called implicitly by
  // use_state and friends; direct use exists for hooks that do
  // not allocate through it.
  [[nodiscard]] std::size_t next_hook_index() noexcept { return next_hook_index_++; }

  // Consumes a slot without storing anything in it, for a hook that
  // only has to keep its place in the order.
  void advance_hook_index() noexcept { ++next_hook_index_; }

  // Restarts the hook counter for a new render pass.
  void begin_render() noexcept { next_hook_index_ = 0; }

  // Puts the render in progress behind the pending work: the nearest
  // Suspense boundary shows its fallback until it is complete. Reset at
  // the start of every render pass, so a pass that does not call
  // this leaves the component unsuspended.
  void suspend(PendingWork pending_work) { pending_work_ = std::move(pending_work); }

  // True the first time the component waits on the pending work, so the
  // runtime attaches one listener however often it waits again.
  [[nodiscard]] bool should_listen_to(const PendingWork& pending_work) {
    return listened_pending_work_.insert(pending_work.id()).second;
  }

  // The pending work the latest render pass ended behind, if any.
  [[nodiscard]] const std::optional<PendingWork>& pending_work() const noexcept { return pending_work_; }

  // The effect slots registered through use_effect, in hook
  // order. They run after each render, once its tree is in the
  // page; scope destruction runs their destructors.
  [[nodiscard]] std::vector<std::shared_ptr<EffectEntry>>& effect_entries() noexcept {
    return effect_entries_;
  }

  // The context values this component provides, one per type. They
  // live exactly as long as the component.
  void provide(std::type_index value_type, std::shared_ptr<const void> value) {
    for (ContextEntry& entry : provided_) {
      if (entry.value_type == value_type) {
        entry.value_storage = std::move(value);
        return;
      }
    }
    provided_.push_back(ContextEntry{value_type, std::move(value)});
  }

  [[nodiscard]] const void* provided(std::type_index value_type) const noexcept {
    return find_context_entry_value(provided_, value_type);
  }

  // Context entries from the enclosing context nodes between this
  // component and its parent scope, nearest first.
  [[nodiscard]] const std::vector<ContextEntry>& inherited_context() const noexcept {
    return inherited_context_;
  }

  void set_inherited_context(std::vector<ContextEntry> context_entries) {
    inherited_context_ = std::move(context_entries);
  }

  // Schedules a re-render. Called by use_state's set; the queue
  // holds at most one pending re-render per component, no matter
  // how many set calls happen in between.
  void schedule_rerender();

  // schedule_rerender as a callable that does nothing once the
  // component is gone, for handles that can outlive it.
  [[nodiscard]] std::function<void()> rerender_trigger() {
    return [this, alive = liveness()] {
      if (!alive.expired()) {
        schedule_rerender();
      }
    };
  }

  // Runs one render pass: restarts the hook counter, renders the
  // component, then queues the registered effects, which run when
  // the scheduler is next free: after the tree is in the page. They
  // do not run for a pass that ends suspended. The return is the fresh node tree to reconcile.
  std::expected<Node, DomError> render_pass();

  // Runs one render pass without running the registered effects:
  // the server renderer's pass, where nothing is mounted.
  Node render_without_effects();

  // Re-renders through the callback the runtime installed when
  // the position mounted; safe to call from a scheduled task.
  void rerender();

  // Runs every effect registered by this component, or their
  // cleanups on destruction. Defined with the hook storage.
  void run_effects();
  void destroy_effects();

  // The scope of the component currently rendering. Valid during
  // mount and render passes only.
  [[nodiscard]] static ComponentScope& current();

 private:
  struct ScopeTask;
  void schedule_effects();

  std::unique_ptr<ComponentBase> component_;
  std::function<std::expected<Node, DomError>(ComponentScope&)> rerender_callback_;
  // One hook's storage and the type it holds.
  struct HookSlot {
    std::shared_ptr<void> value;
    std::type_index value_type{typeid(void)};
  };
  std::vector<HookSlot> hook_slots_;
  std::shared_ptr<void> liveness_{std::make_shared<char>(0)};
  bool rerender_queued_{false};
  bool effects_queued_{false};
  std::size_t next_hook_index_{0};
  std::size_t scope_id_{next_scope_id_.fetch_add(1)};
  ComponentScope* parent_{nullptr};
  Dom* dom_{nullptr};
  std::optional<PendingWork> pending_work_;
  std::set<std::size_t> listened_pending_work_;
  graft::RealizedNode* realized_{nullptr};
  std::vector<std::shared_ptr<EffectEntry>> effect_entries_;
  std::vector<ContextEntry> provided_;
  std::vector<ContextEntry> inherited_context_;
  static inline std::atomic<std::size_t> next_scope_id_{1};
};

}  // namespace graft
#pragma once

#include <algorithm>
#include <any>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <typeindex>
#include <unordered_map>
#include <utility>
#include <vector>

#include "graft/dom.hpp"
#include "graft/element_ref.hpp"
#include "graft/pending_work.hpp"
#include "graft/scope.hpp"
#include "graft/state.hpp"
#include "graft/task.hpp"
#include "graft/transport.hpp"
#include "graft/worker_service.hpp"

namespace graft {

// A dependency list of any length, each entry compared with the
// one at the same position in another list. Heterogeneous types are
// fine: comparison is per entry, never across entries. The list
// holds copies, so it can be compared after the render that built
// it has returned. A pointer or a view copies only itself, so what
// it refers to has to outlive the component.
class DependencyList {
 public:
  DependencyList() = default;

  template <typename... Dependencies>
    requires((!std::same_as<std::decay_t<Dependencies>, DependencyList> && ...) &&
             (std::copy_constructible<std::decay_t<Dependencies>> && ...) &&
             (std::equality_comparable<std::decay_t<Dependencies>> && ...) &&
             (sizeof...(Dependencies) >= 1))
  DependencyList(Dependencies&&... dependencies) {
    entries_.reserve(sizeof...(Dependencies));
    (entries_.push_back(make_entry(std::forward<Dependencies>(dependencies))), ...);
  }

  [[nodiscard]] bool operator==(const DependencyList& other) const {
    return std::ranges::equal(entries_, other.entries_, [](const Entry& left, const Entry& right) {
      return left.equals(left.value, right.value);
    });
  }

 private:
  // One type-erased dependency: its value and the comparison for
  // the value's type. Entries of different types are unequal.
  struct Entry {
    std::any value;
    bool (*equals)(const std::any& left, const std::any& right);
  };

  template <typename Dependency>
  static Entry make_entry(Dependency&& dependency) {
    using Stored = std::decay_t<Dependency>;
    return Entry{
        .value = std::any{std::in_place_type<Stored>, std::forward<Dependency>(dependency)},
        .equals = [](const std::any& left, const std::any& right) {
          const auto* typed_left = std::any_cast<Stored>(&left);
          const auto* typed_right = std::any_cast<Stored>(&right);
          return typed_left != nullptr && typed_right != nullptr && *typed_left == *typed_right;
        },
    };
  }

  std::vector<Entry> entries_;
};

// Convenience for the empty dependency list: an effect built
// with this runs exactly once per component lifetime.
inline const DependencyList& no_dependencies() {
  static const DependencyList dependencies{};
  return dependencies;
}

// An effect body whose return value runs as cleanup: when the
// component re-renders with changed dependencies, or is
// destroyed, the cleanup runs before the body runs again. The
// empty std::function means "no cleanup".
struct EffectBody {
  std::function<void()> run;
  std::function<void()> cleanup;
};

// The stored slot behind one effect. It persists across renders; the
// runtime runs it after a render pass.
class EffectEntry {
 public:
  // Takes the body and dependencies of the render in progress. The
  // body carries that render's values, so it replaces the last one.
  // Without a list the effect runs after every render.
  void update(std::function<EffectBody()> effect_body,
              std::optional<DependencyList> dependencies) {
    effect_body_ = std::move(effect_body);
    dependencies_ = std::move(dependencies);
  }

  // Runs the effect when the list changed since the last run, after
  // the previous run's cleanup.
  void run();

  // Runs the pending cleanup exactly once, when the component is
  // destroyed.
  void run_destructor();

 private:
  std::function<EffectBody()> effect_body_;
  std::optional<DependencyList> dependencies_;
  std::optional<DependencyList> previous_dependencies_;
  EffectBody current_body_;
  bool has_run_{false};
  bool is_cleaned_up_{false};
};

// A value that persists across renders and never marks the
// component dirty. The handle keeps the value alive; assigning
// through it changes the value in place.
template <typename Value>
class Ref {
 public:
  explicit Ref(std::shared_ptr<Value> value) : value_(std::move(value)) {}

  [[nodiscard]] Value& operator*() const { return *value_; }
  [[nodiscard]] Value* operator->() const { return value_.get(); }
  [[nodiscard]] const std::shared_ptr<Value>& get() const { return value_; }

 private:
  std::shared_ptr<Value> value_;
};

// Runs effect_body after every render, once the page shows what
// was rendered, so element refs are set; under a flush strategy that
// defers work, at the next flush, once for all the renders that
// landed before it. The dependencies are compared
// with the previous run's: the effect body and its cleanup only run
// when a dependency changed. Empty dependencies mean the effect
// runs exactly once. The hook must be called unconditionally, in
// the same order every render. The body and what it returns run
// after the render function has returned, so they capture anything
// local to the render by value. A body may set state, or update or
// destroy the app; a cleanup may set state only.
void use_effect(std::function<EffectBody()> effect_body, DependencyList dependencies);

// Runs effect_body after every render, every time.
void use_effect(std::function<EffectBody()> effect_body);

// Mutable state that persists across renders without triggering
// one. Returns a handle keeping the value alive.
template <typename Value, typename Initializer>
  requires std::invocable<Initializer> && std::convertible_to<std::invoke_result_t<Initializer>, Value>
Ref<Value> use_ref(Initializer&& initializer) {
  ComponentScope& scope = ComponentScope::current();
  const std::size_t hook_index = scope.next_hook_index();
  auto& storage = scope.use_hook<std::shared_ptr<Value>>(
      hook_index,
      [&initializer] {
        return std::make_shared<Value>(static_cast<Value>((initializer)()));
      });
  return Ref<Value>{storage};
}

// A memoized value: recomputed only when the dependency list
// differs from the previous render's. The handle keeps the value
// alive; dereference it for the value itself.
template <typename MemoValue>
class Memo {
 public:
  explicit Memo(std::shared_ptr<MemoValue> value) : value_(std::move(value)) {}

  [[nodiscard]] const MemoValue& operator*() const { return *value_; }
  [[nodiscard]] const MemoValue* operator->() const { return value_.get(); }

 private:
  std::shared_ptr<MemoValue> value_;
};

// Computes the value through compute_value when the dependency list
// differs from the previous render's, and reuses the stored value
// otherwise. The hook must be called unconditionally, in the same
// order every render.
template <typename MemoValue, typename Computation>
  requires std::invocable<Computation> &&
           std::convertible_to<std::invoke_result_t<Computation>, MemoValue>
Memo<std::decay_t<MemoValue>> use_memo(Computation&& compute_value, DependencyList dependencies) {
  struct MemoSlot {
    DependencyList dependencies;
    std::shared_ptr<MemoValue> value;
    bool computed{false};
  };

  ComponentScope& scope = ComponentScope::current();
  auto& slot = scope.use_hook<MemoSlot>(scope.next_hook_index(), [] { return MemoSlot{}; });
  if (!slot.computed || slot.dependencies != dependencies) {
    slot.value = std::make_shared<MemoValue>(static_cast<MemoValue>(compute_value()));
    slot.dependencies = std::move(dependencies);
    slot.computed = true;
  }
  return Memo<MemoValue>{slot.value};
}

// Returns the same function until the dependency list changes, then
// the one passed in that render. What it captures by value is what
// that render saw.
template <typename CallbackInput, typename Callback>
  requires std::invocable<Callback, CallbackInput>
std::function<std::invoke_result_t<Callback, CallbackInput>(CallbackInput)> use_callback(
    Callback&& callback, DependencyList dependencies) {
  using Stored = std::function<std::invoke_result_t<Callback, CallbackInput>(CallbackInput)>;
  return *use_memo<Stored>([&callback] { return Stored{std::forward<Callback>(callback)}; },
                           std::move(dependencies));
}

// The current outcome of one use_task slot: the completed value, a
// captured error message, or neither while the task is pending.
template <typename T>
struct AsyncSnapshot {
  std::optional<T> value;
  std::optional<std::string> error;

  [[nodiscard]] bool is_pending() const noexcept {
    return !value.has_value() && !error.has_value();
  }
};

// The result type of a Task<T>. The void task form has no `type`, so
// a factory returning Task<void> fails the use_task constraint.
template <typename TaskType>
struct TaskValue {};

template <typename T>
  requires (!std::is_void_v<T>)
struct TaskValue<Task<T>> {
  using type = T;
};

template <typename TaskType>
using TaskValueT = typename TaskValue<std::remove_cvref_t<TaskType>>::type;

// Runs a Task<T> through make_task: starts it on the first render or
// when the dependency list changes, cancels the previous task before
// restarting, and suspends the render behind a fresh PendingWork
// until the task completes. The completed value or captured error is
// returned through the snapshot. Changing dependencies discards the
// old result; unmounting destroys the task frame.
template <typename MakeTask>
  requires std::invocable<MakeTask> &&
           requires {
             typename TaskValue<std::remove_cvref_t<std::invoke_result_t<MakeTask>>>::type;
           }
AsyncSnapshot<TaskValueT<std::invoke_result_t<MakeTask>>> use_task(
    MakeTask&& make_task, DependencyList dependencies) {
  using Result = TaskValueT<std::invoke_result_t<MakeTask>>;

  struct TaskSlotState {
    DependencyList dependencies;
    bool started{false};
    std::optional<Task<Result>> task;
    std::optional<PendingWork> pending_work;
    AsyncSnapshot<Result> snapshot;
    std::size_t generation{0};
  };

  ComponentScope& scope = ComponentScope::current();
  const std::size_t hook_index = scope.next_hook_index();
  std::shared_ptr<TaskSlotState>& state = scope.use_hook<std::shared_ptr<TaskSlotState>>(
      hook_index, [] { return std::make_shared<TaskSlotState>(); });

  // One suspend-if-incomplete path for both the fresh work started
  // below and the stored work re-suspended on an unchanged render.
  // Uses the scope captured for this render, not a fresh lookup.
  const auto suspend_if_incomplete = [&scope](const PendingWork& work) {
    if (!work.is_complete()) {
      scope.suspend(work);
    }
  };

  if (!state->started || state->dependencies != dependencies) {
    if (state->task.has_value()) {
      state->task->cancel();
    }
    ++state->generation;
    state->snapshot = AsyncSnapshot<Result>{};
    const PendingWork pending_work;
    state->pending_work = pending_work;
    state->dependencies = std::move(dependencies);
    state->started = true;
    const std::size_t generation = state->generation;
    const std::weak_ptr<TaskSlotState> weak_state = state;
    try {
      state->task = make_task();
    } catch (const std::exception& error) {
      state->task.reset();
      state->pending_work.reset();
      const std::string message = error.what();
      state->snapshot.error = message.empty() ? std::string{"unknown error"} : message;
      return state->snapshot;
    } catch (...) {
      state->task.reset();
      state->pending_work.reset();
      state->snapshot.error = std::string{"unknown error"};
      return state->snapshot;
    }
    state->task->start([weak_state, generation, pending_work] {
      const std::shared_ptr<TaskSlotState> locked_state = weak_state.lock();
      if (!locked_state || locked_state->generation != generation ||
          !locked_state->task.has_value()) {
        return;
      }
      try {
        locked_state->snapshot.value = locked_state->task->take_result();
      } catch (const std::exception& error) {
        const std::string message = error.what();
        locked_state->snapshot.error = message.empty() ? std::string{"unknown error"} : message;
      } catch (...) {
        locked_state->snapshot.error = std::string{"unknown error"};
      }
      pending_work.complete();
    });
  }

  // Fresh work after a (re)start, or the stored work on an unchanged
  // render: suspend only while it is incomplete, then return the
  // stored snapshot. A synchronously completed task falls through
  // with complete work and is not suspended.
  if (state->pending_work.has_value()) {
    suspend_if_incomplete(*state->pending_work);
  }
  return state->snapshot;
}

// A state that changes by actions: dispatch folds one into the
// current state and schedules a re-render of the owning component.
// Copies share one state.
template <typename StateValue, typename Action>
class Reducer {
 public:
  Reducer() = default;
  Reducer(State<StateValue> state, std::function<StateValue(const StateValue&, Action)> reduce)
      : state_{std::move(state)}, reduce_{std::move(reduce)} {}

  void dispatch(Action action) const {
    if (state_.bound()) {
      state_.set(reduce_(state_.get(), std::move(action)));
    }
  }

  [[nodiscard]] bool bound() const { return state_.bound(); }
  [[nodiscard]] const StateValue& get() const { return state_.get(); }

 private:
  State<StateValue> state_;
  std::function<StateValue(const StateValue&, Action)> reduce_;
};

// State that starts as initial_state and changes through reduce.
template <typename Action, typename StateValue, typename Reduce>
  requires std::invocable<Reduce&, const StateValue&, Action> &&
           std::convertible_to<std::invoke_result_t<Reduce&, const StateValue&, Action>, StateValue>
Reducer<StateValue, Action> use_reducer(Reduce reduce, StateValue initial_state) {
  return Reducer<StateValue, Action>{use_state<StateValue>(std::move(initial_state)),
                                     std::move(reduce)};
}

// Returns a function that schedules a re-render of the owning
// component, for something it shows that is not component state.
// It does nothing once the component is gone.
inline std::function<void()> use_rerender() {
  return ComponentScope::current().rerender_trigger();
}

// The hook slot behind one use_worker call. It persists across renders;
// the client and handle are acquired on the first render, and the
// callback and rerender trigger are refreshed every render.
template <typename Service>
struct WorkerHookState {
  std::shared_ptr<WorkerClient<Service>> client;
  typename WorkerClient<Service>::Handle handle;
  std::function<void(typename Service::Message)> on_message;
  std::function<void()> rerender;
  bool listener_installed{false};
};

// One cached client's fan-out: one listener, one weak entry per hook.
template <typename Service>
struct WorkerHookDispatch {
  std::unordered_map<std::uint64_t, std::weak_ptr<WorkerHookState<Service>>> hooks_by_client_id;
  bool listener_installed{false};
};

// Process-local cache, function-local static per Service. Holds only
// weak clients, so it never keeps a client or hook alive.
template <typename Service>
struct WorkerClientCacheKey {
  WorkerTransport* transport{nullptr};
  std::type_index service_type{typeid(void)};
  WorkerSharing sharing{WorkerSharing::Shared};
  bool operator==(const WorkerClientCacheKey&) const = default;
};

template <typename Service>
struct WorkerClientCacheKeyHash {
  std::size_t operator()(const WorkerClientCacheKey<Service>& key) const noexcept {
    std::size_t hash = std::hash<WorkerTransport*>{}(key.transport);
    hash ^= std::hash<std::type_index>{}(key.service_type) + 0x9e3779b9u + (hash << 6) + (hash >> 2);
    hash ^= std::hash<int>{}(static_cast<int>(key.sharing)) + 0x9e3779b9u + (hash << 6) + (hash >> 2);
    return hash;
  }
};

template <typename Service>
struct WorkerClientCacheEntry {
  std::weak_ptr<WorkerClient<Service>> client;
  std::shared_ptr<WorkerHookDispatch<Service>> dispatch;
};

template <typename Service>
std::unordered_map<WorkerClientCacheKey<Service>, WorkerClientCacheEntry<Service>,
                   WorkerClientCacheKeyHash<Service>>&
access_worker_client_cache() {
  static std::unordered_map<WorkerClientCacheKey<Service>, WorkerClientCacheEntry<Service>,
                            WorkerClientCacheKeyHash<Service>>
      cache;
  return cache;
}

template <typename Service, typename... MessageTypes>
std::pair<std::shared_ptr<WorkerClient<Service>>, std::shared_ptr<WorkerHookDispatch<Service>>>
acquire_worker_client(const std::shared_ptr<WorkerTransport>& transport, WorkerSharing sharing) {
  auto& cache = access_worker_client_cache<Service>();
  std::erase_if(cache, [](const auto& entry) { return entry.second.client.expired(); });
  const WorkerClientCacheKey<Service> key{.transport = transport.get(),
                                          .service_type = typeid(Service),
                                          .sharing = sharing};
  auto entry_it = cache.find(key);
  if (entry_it != cache.end()) {
    if (auto client = entry_it->second.client.lock()) {
      return {client, entry_it->second.dispatch};
    }
    cache.erase(entry_it);
  }
  auto client = WorkerClient<Service>::template create<MessageTypes...>(transport, sharing);
  auto dispatch = std::make_shared<WorkerHookDispatch<Service>>();
  cache.emplace(key, WorkerClientCacheEntry<Service>{client, dispatch});
  return {std::move(client), std::move(dispatch)};
}

template <typename Service, typename... MessageTypes>
  requires WorkerService<Service> && (MessageCodec<MessageTypes> && ...)
typename WorkerClient<Service>::Handle use_worker(
    std::shared_ptr<WorkerTransport> transport,
    std::function<void(typename Service::Message)> on_message,
    WorkerSharing sharing = WorkerSharing::Shared) {
  ComponentScope& scope = ComponentScope::current();
  auto& state = scope.use_hook<std::shared_ptr<WorkerHookState<Service>>>(
      scope.next_hook_index(),
      [transport, on_message, sharing] {
        // Captures only these three, by value. No client, handle, or
        // listener is created here; the scope is not captured.
        auto fresh = std::make_shared<WorkerHookState<Service>>();
        fresh->on_message = on_message;
        return fresh;
      });
  if (!state->listener_installed) {
    // First render only. Acquire the cached client for
    // (transport.get(), typeid(Service), sharing): lock the cache
    // entry's weak_ptr; if expired, erase the entry and create a fresh
    // client with WorkerClient<Service>::create<MessageTypes...>(transport, sharing)
    // plus a fresh WorkerHookDispatch. If live, reuse both.
    auto [client, dispatch] = acquire_worker_client<Service, MessageTypes...>(transport, sharing);
    state->client = client;
    state->handle = client->handle();
    std::erase_if(dispatch->hooks_by_client_id,
                  [](const auto& entry) { return entry.second.expired(); });
    dispatch->hooks_by_client_id[state->handle.client_id()] = state;
    if (!dispatch->listener_installed) {
      dispatch->listener_installed = true;
      std::weak_ptr<WorkerHookDispatch<Service>> weak_dispatch = dispatch;
      std::weak_ptr<WorkerClient<Service>> weak_client = client;
      client->set_output_listener(
          [weak_dispatch, weak_client](std::uint64_t client_id, Envelope output) {
            auto live_dispatch = weak_dispatch.lock();
            auto live_client = weak_client.lock();
            if (!live_dispatch || !live_client) {
              return;
            }
            auto hook_it = live_dispatch->hooks_by_client_id.find(client_id);
            if (hook_it == live_dispatch->hooks_by_client_id.end()) {
              return;
            }
            auto live_state = hook_it->second.lock();
            if (!live_state) {
              live_dispatch->hooks_by_client_id.erase(hook_it);
              return;
            }
            auto decoded = live_client->decode(output);
            if (!decoded.has_value()) {
              report_worker_decode_failure(decoded.error());
              return;
            }
            if (live_state->on_message) {
              live_state->on_message(*decoded);
            }
            if (live_state->rerender) {
              live_state->rerender();
            }
          });
    }
    state->listener_installed = true;
  }
  // Every render, including the first:
  state->on_message = std::move(on_message);
  state->rerender = scope.rerender_trigger();
  return state->handle;
}

}  // namespace graft
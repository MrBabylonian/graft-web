#pragma once

#include <coroutine>
#include <exception>
#include <functional>
#include <optional>
#include <stdexcept>
#include <utility>

namespace graft {

namespace detail {

// Destroys a coroutine frame whose owner released it while its final
// callback was still running. Symmetric transfer resumes this coroutine
// only after the final suspend await_suspend has returned, so the frame
// is never destroyed inside await_suspend.
struct DeferredFrameDestruction {
  struct promise_type {
    DeferredFrameDestruction get_return_object() noexcept {
      return DeferredFrameDestruction{
          std::coroutine_handle<promise_type>::from_promise(*this)};
    }
    std::suspend_always initial_suspend() const noexcept { return {}; }
    std::suspend_never final_suspend() const noexcept { return {}; }
    void return_void() const noexcept {}
    void unhandled_exception() const noexcept {}
  };

  std::coroutine_handle<promise_type> handle;
};

inline DeferredFrameDestruction destroy_frame_after_final_suspend(
    std::coroutine_handle<> frame) {
  frame.destroy();
  co_return;
}

}  // namespace detail

// A lazy, move-only coroutine task: creating it runs nothing until
// start(). Cancelling or destroying the task destroys the frame
// instead of resuming it, so code past a suspended co_await never
// runs.
template <typename Result>
class Task {
 private:
  struct Promise;

 public:
  using promise_type = Promise;

  Task(Task&& other) noexcept;
  Task& operator=(Task&& other) noexcept;
  Task(const Task&) = delete;
  Task& operator=(const Task&) = delete;
  ~Task();

  void start(std::function<void()> on_complete = {});
  [[nodiscard]] bool done() const noexcept;
  void cancel() noexcept;
  Result take_result();

 private:
  explicit Task(std::coroutine_handle<Promise> handle);

  void destroy_frame() noexcept;

  struct FinalAwaiter {
    [[nodiscard]] bool await_ready() const noexcept { return false; }
    std::coroutine_handle<> await_suspend(std::coroutine_handle<Promise> handle) noexcept;
    void await_resume() const noexcept {}
  };

  struct Promise {
    Task<Result> get_return_object();
    std::suspend_always initial_suspend() const noexcept { return {}; }
    FinalAwaiter final_suspend() noexcept { return {}; }
    void return_value(Result value);
    void unhandled_exception();

    std::optional<Result> result_;
    std::exception_ptr exception_;
    std::function<void()> on_complete_;
    bool result_taken_{false};
    bool on_complete_invoked_{false};
    bool final_callback_active_{false};
    bool destroy_after_final_callback_{false};
  };

  std::coroutine_handle<Promise> handle_{};
  bool started_{false};
  bool cancelled_{false};
};

template <typename Result>
Task<Result>::Task(std::coroutine_handle<Promise> handle) : handle_(handle) {}

template <typename Result>
Task<Result>::Task(Task&& other) noexcept
    : handle_(std::exchange(other.handle_, {})),
      started_(std::exchange(other.started_, false)),
      cancelled_(std::exchange(other.cancelled_, false)) {}

template <typename Result>
Task<Result>& Task<Result>::operator=(Task&& other) noexcept {
  if (this == &other) {
    return *this;
  }
  destroy_frame();
  handle_ = std::exchange(other.handle_, {});
  started_ = std::exchange(other.started_, false);
  cancelled_ = std::exchange(other.cancelled_, false);
  return *this;
}

template <typename Result>
Task<Result>::~Task() {
  destroy_frame();
}

template <typename Result>
void Task<Result>::destroy_frame() noexcept {
  if (handle_ == nullptr) {
    return;
  }
  Promise& promise = handle_.promise();
  if (promise.final_callback_active_) {
    // The final callback still runs on this frame; await_suspend hands
    // the frame to the deferred destroyer once it returns.
    promise.destroy_after_final_callback_ = true;
    handle_ = {};
    return;
  }
  handle_.destroy();
  handle_ = {};
}

template <typename Result>
void Task<Result>::start(std::function<void()> on_complete) {
  if (handle_ == nullptr || started_ || cancelled_ || done()) {
    return;
  }
  started_ = true;
  if (on_complete) {
    handle_.promise().on_complete_ = std::move(on_complete);
  }
  handle_.resume();
}

template <typename Result>
bool Task<Result>::done() const noexcept {
  return cancelled_ || (handle_ != nullptr && handle_.done());
}

template <typename Result>
void Task<Result>::cancel() noexcept {
  if (cancelled_) {
    return;
  }
  cancelled_ = true;
  destroy_frame();
}

template <typename Result>
Result Task<Result>::take_result() {
  if (cancelled_) {
    throw std::logic_error("Task was cancelled");
  }
  if (handle_ == nullptr) {
    throw std::logic_error("Task has no coroutine frame");
  }
  if (!done()) {
    throw std::logic_error("Task has not completed");
  }
  Promise& promise = handle_.promise();
  if (promise.exception_) {
    std::rethrow_exception(promise.exception_);
  }
  if (promise.result_taken_) {
    throw std::logic_error("Task result already taken");
  }
  Result result = std::move(*promise.result_);
  promise.result_taken_ = true;
  return result;
}

template <typename Result>
std::coroutine_handle<> Task<Result>::FinalAwaiter::await_suspend(
    std::coroutine_handle<Promise> handle) noexcept {
  Promise& promise = handle.promise();
  promise.final_callback_active_ = true;
  std::function<void()> callback;
  bool callback_copied = false;
  try {
    callback = promise.on_complete_;
    promise.on_complete_ = {};
    callback_copied = true;
  } catch (...) {
    promise.on_complete_ = {};
    if (!promise.exception_) {
      promise.exception_ = std::current_exception();
    }
  }
  if (callback_copied && callback) {
    promise.on_complete_invoked_ = true;
    try {
      callback();
    } catch (...) {
      if (!promise.exception_) {
        promise.exception_ = std::current_exception();
      }
    }
  }
  callback = {};
  const bool destroy_after_callback = promise.destroy_after_final_callback_;
  promise.final_callback_active_ = false;
  if (destroy_after_callback) {
    try {
      return detail::destroy_frame_after_final_suspend(handle).handle;
    } catch (...) {
      // Scheduling the deferred destroyer failed; leave the frame
      // suspended rather than destroying it inside await_suspend.
      return std::noop_coroutine();
    }
  }
  return std::noop_coroutine();
}

template <typename Result>
Task<Result> Task<Result>::Promise::get_return_object() {
  return Task<Result>{std::coroutine_handle<Promise>::from_promise(*this)};
}

template <typename Result>
void Task<Result>::Promise::return_value(Result value) {
  result_.emplace(std::move(value));
}

template <typename Result>
void Task<Result>::Promise::unhandled_exception() {
  exception_ = std::current_exception();
}

// The void form: same lifecycle rules, no stored result.
template <>
class Task<void> {
 private:
  struct Promise;

 public:
  using promise_type = Promise;

  Task(Task&& other) noexcept;
  Task& operator=(Task&& other) noexcept;
  Task(const Task&) = delete;
  Task& operator=(const Task&) = delete;
  ~Task();

  void start(std::function<void()> on_complete = {});
  [[nodiscard]] bool done() const noexcept;
  void cancel() noexcept;
  void take_result();

 private:
  explicit Task(std::coroutine_handle<Promise> handle);

  void destroy_frame() noexcept;

  struct FinalAwaiter {
    [[nodiscard]] bool await_ready() const noexcept { return false; }
    std::coroutine_handle<> await_suspend(std::coroutine_handle<Promise> handle) noexcept;
    void await_resume() const noexcept {}
  };

  struct Promise {
    Task<void> get_return_object();
    std::suspend_always initial_suspend() const noexcept { return {}; }
    FinalAwaiter final_suspend() noexcept { return {}; }
    void return_void() noexcept {}
    void unhandled_exception();

    std::exception_ptr exception_;
    std::function<void()> on_complete_;
    bool result_taken_{false};
    bool on_complete_invoked_{false};
    bool final_callback_active_{false};
    bool destroy_after_final_callback_{false};
  };

  std::coroutine_handle<Promise> handle_{};
  bool started_{false};
  bool cancelled_{false};
};

inline Task<void>::Task(std::coroutine_handle<Promise> handle) : handle_(handle) {}

inline Task<void>::Task(Task&& other) noexcept
    : handle_(std::exchange(other.handle_, {})),
      started_(std::exchange(other.started_, false)),
      cancelled_(std::exchange(other.cancelled_, false)) {}

inline Task<void>& Task<void>::operator=(Task&& other) noexcept {
  if (this == &other) {
    return *this;
  }
  destroy_frame();
  handle_ = std::exchange(other.handle_, {});
  started_ = std::exchange(other.started_, false);
  cancelled_ = std::exchange(other.cancelled_, false);
  return *this;
}

inline Task<void>::~Task() {
  destroy_frame();
}

inline void Task<void>::destroy_frame() noexcept {
  if (handle_ == nullptr) {
    return;
  }
  Promise& promise = handle_.promise();
  if (promise.final_callback_active_) {
    // The final callback still runs on this frame; await_suspend hands
    // the frame to the deferred destroyer once it returns.
    promise.destroy_after_final_callback_ = true;
    handle_ = {};
    return;
  }
  handle_.destroy();
  handle_ = {};
}

inline void Task<void>::start(std::function<void()> on_complete) {
  if (handle_ == nullptr || started_ || cancelled_ || done()) {
    return;
  }
  started_ = true;
  if (on_complete) {
    handle_.promise().on_complete_ = std::move(on_complete);
  }
  handle_.resume();
}

inline bool Task<void>::done() const noexcept {
  return cancelled_ || (handle_ != nullptr && handle_.done());
}

inline void Task<void>::cancel() noexcept {
  if (cancelled_) {
    return;
  }
  cancelled_ = true;
  destroy_frame();
}

inline void Task<void>::take_result() {
  if (cancelled_) {
    throw std::logic_error("Task was cancelled");
  }
  if (handle_ == nullptr) {
    throw std::logic_error("Task has no coroutine frame");
  }
  if (!done()) {
    throw std::logic_error("Task has not completed");
  }
  Promise& promise = handle_.promise();
  if (promise.exception_) {
    std::rethrow_exception(promise.exception_);
  }
  if (promise.result_taken_) {
    throw std::logic_error("Task result already taken");
  }
  promise.result_taken_ = true;
}

inline std::coroutine_handle<> Task<void>::FinalAwaiter::await_suspend(
    std::coroutine_handle<Promise> handle) noexcept {
  Promise& promise = handle.promise();
  promise.final_callback_active_ = true;
  std::function<void()> callback;
  bool callback_copied = false;
  try {
    callback = promise.on_complete_;
    promise.on_complete_ = {};
    callback_copied = true;
  } catch (...) {
    promise.on_complete_ = {};
    if (!promise.exception_) {
      promise.exception_ = std::current_exception();
    }
  }
  if (callback_copied && callback) {
    promise.on_complete_invoked_ = true;
    try {
      callback();
    } catch (...) {
      if (!promise.exception_) {
        promise.exception_ = std::current_exception();
      }
    }
  }
  callback = {};
  const bool destroy_after_callback = promise.destroy_after_final_callback_;
  promise.final_callback_active_ = false;
  if (destroy_after_callback) {
    try {
      return detail::destroy_frame_after_final_suspend(handle).handle;
    } catch (...) {
      // Scheduling the deferred destroyer failed; leave the frame
      // suspended rather than destroying it inside await_suspend.
      return std::noop_coroutine();
    }
  }
  return std::noop_coroutine();
}

inline Task<void> Task<void>::Promise::get_return_object() {
  return Task<void>{std::coroutine_handle<Promise>::from_promise(*this)};
}

inline void Task<void>::Promise::unhandled_exception() {
  exception_ = std::current_exception();
}

}  // namespace graft

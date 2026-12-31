#pragma once

#include <coroutine>
#include <exception>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace graft {

// A resolved fetch outcome: the body text and the HTTP status.
struct FetchResponse {
  std::string body;
  int status{200};
};

// What a host provides to make `fetch(url)` real: the browser
// implementation connects to the `fetch` Promise through Embind;
// tests settle promises by hand. Every promise is settled at most
// once, through settle or fail; a promise whose frame is destroyed
// first is untracked instead, and a later settle or fail is a no-op.
class PromiseSource {
 public:
  virtual ~PromiseSource() = default;

  // Called when a fetch frame suspends: the host takes ownership of
  // the promise and settles it whenever the underlying promise
  // resolves or rejects.
  virtual void track(std::string_view url, class FetchPromise& promise) = 0;

  // Called when a promise is destroyed before it settled: a source
  // that stored its address drops it. A source that never stores a
  // pointer leaves this no-op.
  virtual void untrack(class FetchPromise&) {}
};

// Thrown at a `co_await graft::fetch(...)` site when the browser
// promise rejects: a network failure or a non-2xx status.
class FetchError final : public std::exception {
 public:
  explicit FetchError(std::string message) : message_(std::move(message)) {}

  [[nodiscard]] const std::string& message() const noexcept { return message_; }
  [[nodiscard]] const char* what() const noexcept override;

 private:
  std::string message_;
};

// The promise object a fetch coroutine suspends on. When the host
// settles the promise, resumption runs through the continuation
// hook: the value becomes the co_await result, rejection throws at
// the co_await site.
//
// Cancellation contract for use_effect: the effect cleanup cancels
// the Task that owns the fetch frame. Cancelling destroys the
// suspended frame; ~FetchPromise() untracks the promise through the
// installed PromiseSource while the frame is still alive, so a later
// settle()/fail() is a no-op and a stale response never runs past the
// cancelled co_await. The host may keep the underlying request
// running; only the delivery is dropped.
class FetchPromise {
 public:
  FetchPromise(PromiseSource& source, std::string url);
  ~FetchPromise();

  bool await_ready() const noexcept;
  std::coroutine_handle<> await_suspend(std::coroutine_handle<> continuation) noexcept;
  FetchResponse await_resume();

  void settle(FetchResponse response);
  void fail(std::string message);

  [[nodiscard]] std::coroutine_handle<> continuation() const noexcept { return continuation_; }

 private:
  void resume_continuation();

  PromiseSource& source_;
  std::string url_;
  std::coroutine_handle<> continuation_;
  std::optional<FetchResponse> response_;
  std::optional<std::string> error_message_;
  bool settled_{false};
  bool untracked_{false};
};

// Starts a fetch for `url`. Awaiting it suspends the current
// coroutine and hands the promise to the installed promise source.
// The frame stays parked until the source settles it, or is destroyed
// (with the promise untracked) when its Task is cancelled or dropped.
FetchPromise fetch(std::string url);

// The runner the graft runtime dispatches suspended frames through.
// Every settled fetch resumes through here, so the browser
// implementation can hand control to its scheduler instead of
// resuming inside the promise callback. With none installed, the
// frame resumes on the settling thread.
void set_fetch_continuation(std::function<void(std::coroutine_handle<> continuation)> resume);

// Installs the promise source fetch() goes through. Called once
// at startup by the browser glue or by a test.
void set_fetch_promise_source(PromiseSource& source);

}  // namespace graft
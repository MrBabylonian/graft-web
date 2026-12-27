#include "graft/fetch.hpp"

#include <memory>
#include <utility>

namespace graft {

namespace {

// Where suspended fetch frames go to resume. The browser runtime
// installs a hook that hands frames to its scheduler; with none
// installed the frame resumes on the settling thread.
std::function<void(std::coroutine_handle<> continuation)>& continuation_hook() {
  static std::function<void(std::coroutine_handle<> continuation)> hook;
  return hook;
}

// The promise source fetch() registers with: set once at startup
// by the browser glue (Embind code for the fetch Promise) or by
// a test. Before that, fetch() parks its frame.
PromiseSource*& promise_source() {
  static PromiseSource* source = nullptr;
  return source;
}

// The stand-in source used before one is installed: tracks the
// promise and never settles it, so the frame stays parked.
class ParkingPromiseSource final : public PromiseSource {
 public:
  void track(std::string_view, FetchPromise& promise) override { parked_promise_ = &promise; }

 private:
  FetchPromise* parked_promise_{nullptr};
};

}  // namespace

void set_fetch_continuation(
    std::function<void(std::coroutine_handle<> continuation)> resume) {
  continuation_hook() = std::move(resume);
}

void set_fetch_promise_source(PromiseSource& source) { promise_source() = &source; }

const char* FetchError::what() const noexcept { return message_.c_str(); }

FetchPromise::FetchPromise(PromiseSource& source, std::string url)
    : source_(source), url_(std::move(url)) {}

bool FetchPromise::await_ready() const noexcept { return settled_; }

std::coroutine_handle<> FetchPromise::await_suspend(std::coroutine_handle<> continuation)
    noexcept {
  continuation_ = continuation;
  suspended_ = true;
  // The frame stays alive (detached) until the source settles the
  // promise; the source keeps this promise alive through its own
  // registration.
  source_.track(url_, *this);
  return std::noop_coroutine();
}

FetchResponse FetchPromise::await_resume() {
  if (error_message_) {
    throw FetchError(*error_message_);
  }
  if (!response_) {
    // Cancelled while parked: the frame was resumed to run past the
    // co_await with no result. Hand back an empty response; the
    // cancelled effect's continuation checks its own state.
    return FetchResponse{};
  }
  return *response_;
}

void FetchPromise::settle(FetchResponse response) {
  if (settled_) {
    return;
  }
  settled_ = true;
  response_ = std::move(response);
  resume_continuation();
}

void FetchPromise::fail(std::string message) {
  if (settled_) {
    return;
  }
  settled_ = true;
  error_message_ = std::move(message);
  resume_continuation();  // await_resume throws at the co_await site
}

void FetchPromise::cancel() {
  if (settled_) {
    return;
  }
  settled_ = true;
  if (suspended_ && continuation_) {
    // The effect that owned this fetch is gone: park the frame at
    // its final suspend point so the task that owns it still
    // destroys it exactly once. A later settle()/fail() is a no-op.
    continuation_.resume();
    continuation_ = {};
  }
}

void FetchPromise::resume_continuation() {
  const auto continuation = continuation_;
  if (continuation_hook()) {
    continuation_hook()(continuation);
    return;
  }
  continuation.resume();
}

FetchPromise fetch(std::string url) {
  if (promise_source() == nullptr) {
    // No host installed yet: park the frame pending forever rather
    // than guessing a source.
    static ParkingPromiseSource parking_source;
    return FetchPromise(parking_source, std::move(url));
  }
  return FetchPromise(*promise_source(), std::move(url));
}

}  // namespace graft
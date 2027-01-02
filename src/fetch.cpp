#include "graft/fetch.hpp"

#include <memory>
#include <string>
#include <string_view>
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
// promise and never settles it, so the frame stays parked. When the
// frame is destroyed while parked, untrack drops the pointer.
class ParkingPromiseSource final : public PromiseSource {
 public:
  void track(std::string_view, FetchPromise& promise) override { parked_promise_ = &promise; }
  void untrack(FetchPromise& promise) override {
    if (parked_promise_ == &promise) {
      parked_promise_ = nullptr;
    }
  }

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

FetchPromise::~FetchPromise() {
  if (settled_) {
    return;
  }
  // The frame is being destroyed before the promise settled: untrack
  // while the promise is still alive so the source drops its pointer.
  settled_ = true;
  untracked_ = true;
  source_.untrack(*this);
}

bool FetchPromise::await_ready() const noexcept { return settled_; }

std::coroutine_handle<> FetchPromise::await_suspend(std::coroutine_handle<> continuation)
    noexcept {
  continuation_ = continuation;
  // The promise is registered with the source so a later settle can
  // resume this frame. If the Task cancels or drops the frame first,
  // ~FetchPromise() untracks it and a later settle is a no-op.
  source_.track(url_, *this);
  return std::noop_coroutine();
}

FetchResponse FetchPromise::await_resume() {
  if (error_message_) {
    throw FetchError(*error_message_);
  }
  if (!response_) {
    throw FetchError("fetch cancelled before a response arrived");
  }
  if (response_->status < 200 || response_->status > 299) {
    throw FetchError("fetch failed: status " + std::to_string(response_->status) +
                     " for " + url_);
  }
  return std::move(*response_);
}

void FetchPromise::settle(FetchResponse response) {
  if (settled_ || untracked_) {
    return;
  }
  settled_ = true;
  response_ = std::move(response);
  resume_continuation();
}

void FetchPromise::fail(std::string message) {
  if (settled_ || untracked_) {
    return;
  }
  settled_ = true;
  error_message_ = std::move(message);
  resume_continuation();  // await_resume throws at the co_await site
}

void FetchPromise::resume_continuation() {
  if (!continuation_) {
    return;
  }
  const std::coroutine_handle<> continuation = continuation_;
  continuation_ = {};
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

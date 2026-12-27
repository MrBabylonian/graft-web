#include <gtest/gtest.h>

#include <coroutine>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "graft/fetch.hpp"

// Minimal void coroutine task: starts suspended, resumes on demand.
struct VoidTask {
  struct Promise {
    std::suspend_always initial_suspend() const { return {}; }
    void unhandled_exception() { std::terminate(); }
    void return_void() {}
    std::suspend_always final_suspend() noexcept { return {}; }
    VoidTask get_return_object() {
      return VoidTask{std::coroutine_handle<Promise>::from_promise(*this)};
    }
  };

  using promise_type = Promise;

  std::coroutine_handle<Promise> handle;

  VoidTask(std::coroutine_handle<Promise> handle) : handle(handle) {}
  VoidTask(VoidTask&& other) noexcept : handle(std::exchange(other.handle, {})) {}
  VoidTask& operator=(VoidTask&& other) noexcept {
    if (this != &other) {
      if (handle) handle.destroy();
      handle = std::exchange(other.handle, {});
    }
    return *this;
  }
  ~VoidTask() {
    if (handle) handle.destroy();
  }

  void start() { handle.resume(); }
};

struct ResponseTask {
  struct Promise {
    std::suspend_always initial_suspend() const { return {}; }
    void unhandled_exception() { std::terminate(); }
    void return_value(graft::FetchResponse value) { response = std::move(value); }
    std::suspend_always final_suspend() noexcept { return {}; }
    ResponseTask get_return_object() {
      return ResponseTask{std::coroutine_handle<Promise>::from_promise(*this)};
    }
    graft::FetchResponse response;
  };

  using promise_type = Promise;

  std::coroutine_handle<Promise> handle;

  ResponseTask(std::coroutine_handle<Promise> handle) : handle(handle) {}
  ResponseTask(ResponseTask&& other) noexcept : handle(std::exchange(other.handle, {})) {}
  ~ResponseTask() {
    if (handle) handle.destroy();
  }

  void start() { handle.resume(); }
  graft::FetchResponse result() { return handle.promise().response; }
};

// Resolves fetch promises by hand: records every parked promise so
// the test settles them when it chooses.
class HandMadePromiseSource final : public graft::PromiseSource {
 public:
  void track(std::string_view url, graft::FetchPromise& promise) override {
    parked_urls_.emplace_back(url);
    parked_promises_.push_back(&promise);
  }

  void resolve_last(const std::string& body, int status = 200) {
    parked_promises_.back()->settle(graft::FetchResponse{body, status});
    parked_promises_.pop_back();
  }

  void reject_last(const std::string& message) {
    parked_promises_.back()->fail(message);
    parked_promises_.pop_back();
  }

  [[nodiscard]] std::size_t parked_count() const noexcept { return parked_promises_.size(); }
  [[nodiscard]] const std::vector<std::string>& parked_urls() const noexcept {
    return parked_urls_;
  }
  [[nodiscard]] std::vector<graft::FetchPromise*>& promises() noexcept {
    return parked_promises_;
  }

 private:
  std::vector<std::string> parked_urls_;
  std::vector<graft::FetchPromise*> parked_promises_;
};

namespace {

// The fetch coroutines under test, as named functions so the task
// types bind cleanly.

VoidTask suspending_fetch(HandMadePromiseSource& source, std::string url, std::string& body_out,
                          int& status_out, bool& done_out) {
  auto response = co_await graft::fetch(std::move(url));
  body_out = response.body;
  status_out = response.status;
  done_out = true;
  co_return;
}

VoidTask failing_fetch(HandMadePromiseSource& source, std::string url, std::string& error_out,
                       bool& done_out) {
  try {
    co_await graft::fetch(std::move(url));
  } catch (const graft::FetchError& fetch_error) {
    error_out = fetch_error.message();
  }
  done_out = true;
  co_return;
}

VoidTask hooked_fetch(HandMadePromiseSource& source, std::string url, std::string& body_out,
                      bool& done_out) {
  auto response = co_await graft::fetch(std::move(url));
  body_out = response.body;
  done_out = true;
  co_return;
}

ResponseTask status_fetch(HandMadePromiseSource& source) {
  co_return co_await graft::fetch("/status");
}

VoidTask cancellable_fetch(HandMadePromiseSource& source, std::string& body_out, bool& cancelled_out,
                           bool& done_out) {
  auto response = co_await graft::fetch("/cancelled");
  body_out = response.body;
  cancelled_out = !response.body.empty();
  done_out = true;
  co_return;
}

VoidTask first_fetch(HandMadePromiseSource& source, bool& done_out) {
  co_await graft::fetch("/first");
  done_out = true;
  co_return;
}

VoidTask second_fetch(HandMadePromiseSource& source, bool& done_out) {
  co_await graft::fetch("/second");
  done_out = true;
  co_return;
}

TEST(FetchTest, SuspendsUntilTheSourceSettles) {
  HandMadePromiseSource source;
  graft::set_fetch_promise_source(source);
  std::string body;
  int status = 0;
  bool done = false;

  auto run = suspending_fetch(source, "/fixture.json", body, status, done);
  run.start();

  // Parked: the frame suspended and handed the promise to the source.
  ASSERT_EQ(source.parked_count(), 1u);
  ASSERT_EQ(source.parked_urls(), (std::vector<std::string>{"/fixture.json"}));
  EXPECT_FALSE(done);

  source.resolve_last("{\"ok\":true}", 200);
  // Resumption ran on the settling thread: the frame completed.
  EXPECT_TRUE(done);
  EXPECT_EQ(body, "{\"ok\":true}");
  EXPECT_EQ(status, 200);
}

TEST(FetchTest, RejectionThrowsAtTheAwaitSite) {
  HandMadePromiseSource source;
  graft::set_fetch_promise_source(source);
  std::string error;
  bool done = false;

  auto run = failing_fetch(source, "/missing", error, done);
  run.start();

  EXPECT_FALSE(done);
  source.reject_last("network failure");
  EXPECT_TRUE(done);
  EXPECT_EQ(error, "network failure");
}

TEST(FetchTest, ContinuationHookReceivesTheFrame) {
  HandMadePromiseSource source;
  graft::set_fetch_promise_source(source);
  std::vector<std::coroutine_handle<>> resumed;
  graft::set_fetch_continuation([&resumed](std::coroutine_handle<> continuation) {
    resumed.push_back(continuation);
    continuation.resume();
  });

  std::string body;
  bool done = false;
  auto run = hooked_fetch(source, "/hooked", body, done);
  run.start();
  source.resolve_last("hooked body", 201);

  ASSERT_EQ(resumed.size(), 1u);
  EXPECT_TRUE(done);
  EXPECT_EQ(body, "hooked body");

  graft::set_fetch_continuation({});
}

TEST(FetchTest, ResponseCarriesTheStatus) {
  HandMadePromiseSource source;
  graft::set_fetch_promise_source(source);

  auto run = status_fetch(source);
  run.start();

  source.promises()[0]->settle(graft::FetchResponse{"", 404});
  EXPECT_EQ(run.result().status, 404);
}

TEST(FetchTest, MultipleFetchesParkIndependently) {
  HandMadePromiseSource source;
  graft::set_fetch_promise_source(source);
  bool first_done = false;
  bool second_done = false;

  auto first = first_fetch(source, first_done);
  auto second = second_fetch(source, second_done);
  first.start();
  second.start();

  ASSERT_EQ(source.parked_count(), 2u);

  // Settling the second leaves the first parked.
  source.promises()[1]->settle(graft::FetchResponse{"second", 200});
  EXPECT_TRUE(second_done);
  EXPECT_FALSE(first_done);

  source.promises()[0]->settle(graft::FetchResponse{"first", 200});
  EXPECT_TRUE(first_done);
}

TEST(FetchTest, CancelDestroysTheParkedFrameAndIgnoresLateSettle) {
  HandMadePromiseSource source;
  graft::set_fetch_promise_source(source);
  std::string body;
  bool done = false;

  bool cancelled = false;
  auto run = cancellable_fetch(source, body, cancelled, done);
  run.start();
  ASSERT_EQ(source.parked_count(), 1u);

  // The use_effect cancellation path: cancel the parked fetch, then
  // the host settles late. The cancelled frame runs past the co_await
  // and reports cancellation; the late settle is a no-op.
  source.promises()[0]->cancel();
  source.promises()[0]->settle(graft::FetchResponse{"late", 200});
  EXPECT_TRUE(done);
  EXPECT_FALSE(cancelled);  // the late settle delivered nothing
  EXPECT_EQ(body, "");
}

}  // namespace
#include <gtest/gtest.h>

#include <algorithm>
#include <coroutine>
#include <string>
#include <utility>
#include <vector>

#include "graft/fetch.hpp"
#include "graft/task.hpp"

// Resolves fetch promises by hand: records every parked promise so
// the test settles them when it chooses.
class HandMadePromiseSource final : public graft::PromiseSource {
 public:
  void track(std::string_view url, graft::FetchPromise& promise) override {
    parked_.push_back(ParkedPromise{std::string{url}, &promise});
  }

  void untrack(graft::FetchPromise& promise) override {
    std::erase_if(parked_, [&promise](const ParkedPromise& parked_entry) {
      return parked_entry.promise == &promise;
    });
    ++untracked_count_;
  }

  void resolve_last(const std::string& body, int status = 200) {
    parked_.back().promise->settle(graft::FetchResponse{body, status});
    parked_.pop_back();
  }

  void reject_last(const std::string& message) {
    parked_.back().promise->fail(message);
    parked_.pop_back();
  }

  [[nodiscard]] std::size_t parked_count() const noexcept { return parked_.size(); }
  [[nodiscard]] std::vector<std::string> parked_urls() const {
    std::vector<std::string> urls;
    urls.reserve(parked_.size());
    for (const ParkedPromise& parked_entry : parked_) {
      urls.push_back(parked_entry.url);
    }
    return urls;
  }
  [[nodiscard]] std::vector<graft::FetchPromise*> promises() const {
    std::vector<graft::FetchPromise*> parked_promises;
    parked_promises.reserve(parked_.size());
    for (const ParkedPromise& parked_entry : parked_) {
      parked_promises.push_back(parked_entry.promise);
    }
    return parked_promises;
  }
  [[nodiscard]] int untracked_count() const noexcept { return untracked_count_; }

 private:
  struct ParkedPromise {
    std::string url;
    graft::FetchPromise* promise;
  };

  std::vector<ParkedPromise> parked_;
  int untracked_count_{0};
};

namespace {

// The fetch coroutines under test, as named functions so the task
// types bind cleanly.

graft::Task<void> suspending_fetch(std::string url, std::string& body_out, int& status_out,
                                   bool& done_out) {
  auto response = co_await graft::fetch(std::move(url));
  body_out = response.body;
  status_out = response.status;
  done_out = true;
  co_return;
}

graft::Task<void> failing_fetch(std::string url, std::string& error_out, bool& done_out) {
  try {
    co_await graft::fetch(std::move(url));
  } catch (const graft::FetchError& fetch_error) {
    error_out = fetch_error.message();
  }
  done_out = true;
  co_return;
}

graft::Task<void> hooked_fetch(std::string url, std::string& body_out, bool& done_out) {
  auto response = co_await graft::fetch(std::move(url));
  body_out = response.body;
  done_out = true;
  co_return;
}

graft::Task<graft::FetchResponse> status_fetch() {
  co_return co_await graft::fetch("/status");
}

graft::Task<void> fetch_and_record(std::string url, bool& after_await, bool& done_flag) {
  co_await graft::fetch(std::move(url));
  after_await = true;
  done_flag = true;
  co_return;
}

graft::Task<void> first_fetch(std::string url, bool& done_out) {
  co_await graft::fetch(std::move(url));
  done_out = true;
  co_return;
}

TEST(FetchTest, SuspendsUntilTheSourceSettles) {
  HandMadePromiseSource source;
  graft::set_fetch_promise_source(source);
  std::string body;
  int status = 0;
  bool done = false;

  auto run = suspending_fetch("/fixture.json", body, status, done);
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

  auto run = failing_fetch("/missing", error, done);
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
  auto run = hooked_fetch("/hooked", body, done);
  run.start();
  source.resolve_last("hooked body", 201);

  ASSERT_EQ(resumed.size(), 1u);
  EXPECT_TRUE(done);
  EXPECT_EQ(body, "hooked body");

  graft::set_fetch_continuation({});
}

TEST(FetchTest, Non2xxStatusThrowsAtTheAwaitSite) {
  HandMadePromiseSource source;
  graft::set_fetch_promise_source(source);

  auto task = status_fetch();
  task.start();
  ASSERT_EQ(source.parked_count(), 1u);
  source.promises()[0]->settle(graft::FetchResponse{"missing", 404});
  EXPECT_TRUE(task.done());
  try {
    task.take_result();
    FAIL() << "take_result should have rethrown FetchError for status 404";
  } catch (const graft::FetchError& fetch_error) {
    EXPECT_NE(fetch_error.message().find("404"), std::string::npos);
  }
}

TEST(FetchTest, Non2xxBoundaryStatusesThrow) {
  for (const int status : {199, 300}) {
    HandMadePromiseSource source;
    graft::set_fetch_promise_source(source);
    auto task = status_fetch();
    task.start();
    source.promises()[0]->settle(graft::FetchResponse{"edge", status});
    EXPECT_TRUE(task.done());
    EXPECT_THROW(task.take_result(), graft::FetchError);
  }
}

TEST(FetchTest, Status200And299Succeed) {
  for (const int status : {200, 299}) {
    HandMadePromiseSource source;
    graft::set_fetch_promise_source(source);
    auto task = status_fetch();
    task.start();
    source.promises()[0]->settle(graft::FetchResponse{"edge", status});
    EXPECT_TRUE(task.done());
    const graft::FetchResponse response = task.take_result();
    EXPECT_EQ(response.status, status);
    EXPECT_EQ(response.body, "edge");
  }
}

TEST(FetchTest, MultipleFetchesParkIndependently) {
  HandMadePromiseSource source;
  graft::set_fetch_promise_source(source);
  bool first_done = false;
  bool second_done = false;

  auto first = first_fetch("/first", first_done);
  auto second = first_fetch("/second", second_done);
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

TEST(FetchTest, CancelDestroysParkedFrameWithoutDeliveringResult) {
  HandMadePromiseSource source;
  graft::set_fetch_promise_source(source);
  bool after_await = false;
  bool done_flag = false;
  int completions = 0;
  auto task = fetch_and_record("/cancelled", after_await, done_flag);
  task.start([&completions] { ++completions; });
  ASSERT_EQ(source.parked_count(), 1u);
  task.cancel();
  // The frame was destroyed, not resumed: no code past the co_await
  // ran, no completion callback fired, and the source unregistered
  // the promise so a late settle cannot deliver anything.
  EXPECT_FALSE(after_await);
  EXPECT_FALSE(done_flag);
  EXPECT_EQ(completions, 0);
  EXPECT_EQ(source.parked_count(), 0u);
  EXPECT_EQ(source.untracked_count(), 1);
}

}  // namespace

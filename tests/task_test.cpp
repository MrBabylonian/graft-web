#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "graft/fetch.hpp"
#include "graft/task.hpp"

namespace {

// Records tracked promises and untracks on request, so a test can
// prove a cancelled frame was unregistered.
class ManualPromiseSource final : public graft::PromiseSource {
 public:
  void track(std::string_view, graft::FetchPromise& promise) override {
    tracked_promises_.push_back(&promise);
  }
  void untrack(graft::FetchPromise& promise) override {
    std::erase(tracked_promises_, &promise);
    ++untracked_count_;
  }
  void resolve_last(const std::string& body, int status = 200) {
    tracked_promises_.back()->settle(graft::FetchResponse{body, status});
    tracked_promises_.pop_back();
  }
  [[nodiscard]] std::size_t tracked_count() const noexcept { return tracked_promises_.size(); }
  [[nodiscard]] int untracked_count() const noexcept { return untracked_count_; }

 private:
  std::vector<graft::FetchPromise*> tracked_promises_;
  int untracked_count_{0};
};

graft::Task<int> compute_answer(int input) {
  co_return input + 1;
}

graft::Task<void> set_flag(bool& flag) {
  flag = true;
  co_return;
}

graft::Task<void> throw_runtime_error() {
  throw std::runtime_error("boom");
  co_return;
}

graft::Task<graft::FetchResponse> load_fixture(std::string url) {
  co_return co_await graft::fetch(std::move(url));
}

graft::Task<void> fetch_and_record(std::string url, bool& after_await, bool& done_flag) {
  co_await graft::fetch(std::move(url));
  after_await = true;
  done_flag = true;
  co_return;
}

TEST(TaskTest, StartsLazyAndCompletesOnStart) {
  int completions = 0;
  auto task = compute_answer(41);
  EXPECT_FALSE(task.done());
  task.start([&completions] { ++completions; });
  EXPECT_TRUE(task.done());
  EXPECT_EQ(completions, 1);
  EXPECT_EQ(task.take_result(), 42);
}

TEST(TaskTest, VoidTaskCompletes) {
  bool flag = false;
  auto task = set_flag(flag);
  EXPECT_FALSE(task.done());
  task.start();
  EXPECT_TRUE(task.done());
  EXPECT_TRUE(flag);
  EXPECT_NO_THROW(task.take_result());
}

TEST(TaskTest, TakeResultRethrowsStoredException) {
  auto task = throw_runtime_error();
  task.start();
  EXPECT_TRUE(task.done());
  try {
    task.take_result();
    FAIL() << "take_result should have rethrown";
  } catch (const std::runtime_error& error) {
    EXPECT_EQ(std::string{error.what()}, "boom");
  }
}

TEST(TaskTest, TakeResultBeforeDoneThrowsLogicError) {
  auto task = compute_answer(1);
  EXPECT_THROW(task.take_result(), std::logic_error);
}

TEST(TaskTest, MoveTransfersOwnership) {
  auto first = compute_answer(41);
  graft::Task<int> second = std::move(first);
  EXPECT_FALSE(first.done());
  second.start();
  EXPECT_TRUE(second.done());
  EXPECT_EQ(second.take_result(), 42);
}

TEST(TaskTest, CancelDestroysSuspendedFrameAndUntracks) {
  ManualPromiseSource source;
  graft::set_fetch_promise_source(source);
  bool after_await = false;
  bool done_flag = false;
  int completions = 0;
  auto task = fetch_and_record("/cancelled", after_await, done_flag);
  task.start([&completions] { ++completions; });
  ASSERT_EQ(source.tracked_count(), 1u);
  task.cancel();
  EXPECT_TRUE(task.done());
  EXPECT_FALSE(after_await);
  EXPECT_FALSE(done_flag);
  EXPECT_EQ(completions, 0);
  EXPECT_EQ(source.tracked_count(), 0u);
  EXPECT_EQ(source.untracked_count(), 1);
  EXPECT_THROW(task.take_result(), std::logic_error);
}

TEST(TaskTest, DestructorDestroysSuspendedFrameAndUntracks) {
  ManualPromiseSource source;
  graft::set_fetch_promise_source(source);
  bool after_await = false;
  bool done_flag = false;
  {
    auto task = fetch_and_record("/dropped", after_await, done_flag);
    task.start();
    ASSERT_EQ(source.tracked_count(), 1u);
  }
  EXPECT_FALSE(after_await);
  EXPECT_FALSE(done_flag);
  EXPECT_EQ(source.tracked_count(), 0u);
  EXPECT_EQ(source.untracked_count(), 1);
}

TEST(TaskTest, CoAwaitFetchSuccess) {
  ManualPromiseSource source;
  graft::set_fetch_promise_source(source);
  auto task = load_fixture("/fixture.json");
  task.start();
  ASSERT_EQ(source.tracked_count(), 1u);
  source.resolve_last("{\"ok\":true}", 200);
  EXPECT_TRUE(task.done());
  const graft::FetchResponse response = task.take_result();
  EXPECT_EQ(response.body, "{\"ok\":true}");
  EXPECT_EQ(response.status, 200);
}

TEST(TaskTest, MoveAssignDestroysOldFrameAndUntracks) {
  ManualPromiseSource source;
  graft::set_fetch_promise_source(source);
  bool after_await = false;
  bool done_flag = false;
  auto parked = fetch_and_record("/cancelled", after_await, done_flag);
  parked.start();
  ASSERT_EQ(source.tracked_count(), 1u);
  bool flag = false;
  auto fresh = set_flag(flag);
  parked = std::move(fresh);
  // Move-assignment destroyed the parked frame: the source untracked
  // it and the code after the co_await never ran.
  EXPECT_FALSE(after_await);
  EXPECT_FALSE(done_flag);
  EXPECT_EQ(source.tracked_count(), 0u);
  EXPECT_EQ(source.untracked_count(), 1);
  parked.start();
  EXPECT_TRUE(parked.done());
  EXPECT_TRUE(flag);
  EXPECT_NO_THROW(parked.take_result());
}

TEST(TaskTest, CancelAfterDoneDestroysFrameAndTakeThrowsCancelled) {
  auto task = compute_answer(41);
  task.start();
  EXPECT_TRUE(task.done());
  task.cancel();
  EXPECT_TRUE(task.done());
  // Guard order: cancelled is checked first, even though the task
  // had completed before the cancel destroyed its frame.
  EXPECT_THROW(task.take_result(), std::logic_error);
  task.cancel();  // second cancel is a no-op
  EXPECT_TRUE(task.done());
}

TEST(TaskTest, DestructorDestroysCompletedFrameAndDoesNotUntrackTwice) {
  ManualPromiseSource source;
  graft::set_fetch_promise_source(source);
  {
    auto task = load_fixture("/completed.json");
    task.start();
    ASSERT_EQ(source.tracked_count(), 1u);
    source.resolve_last("done", 200);
    EXPECT_TRUE(task.done());
    EXPECT_EQ(task.take_result().body, "done");
    // resolve_last removed the settled promise from the tracked list,
    // mirroring the browser trampoline erasing its slot on delivery.
    EXPECT_EQ(source.tracked_count(), 0u);
  }
  // The destructor destroys the completed frame exactly once (the
  // native-asan gate fails on a leaked frame). The promise is already
  // settled and no longer tracked, so its destructor must not call
  // untrack: untracked_count stays 0 and tracked_count stays 0; a
  // destructor that untracked a settled promise would count 1.
  EXPECT_EQ(source.untracked_count(), 0);
  EXPECT_EQ(source.tracked_count(), 0u);
}

TEST(TaskTest, SecondTakeResultThrowsAlreadyTaken) {
  auto task = compute_answer(41);
  task.start();
  EXPECT_EQ(task.take_result(), 42);
  EXPECT_THROW(task.take_result(), std::logic_error);
  bool flag = false;
  auto void_task = set_flag(flag);
  void_task.start();
  EXPECT_NO_THROW(void_task.take_result());
  EXPECT_THROW(void_task.take_result(), std::logic_error);
}

TEST(TaskTest, SecondStartIsNoOpAndDoesNotInvokeSecondCallback) {
  int first_completions = 0;
  int second_completions = 0;
  auto task = compute_answer(41);
  task.start([&first_completions] { ++first_completions; });
  task.start([&second_completions] { ++second_completions; });
  EXPECT_TRUE(task.done());
  EXPECT_EQ(first_completions, 1);
  EXPECT_EQ(second_completions, 0);
  EXPECT_EQ(task.take_result(), 42);
}

TEST(TaskTest, ReentrantCancelThenThrowInCallbackStaysCancelled) {
  auto task = compute_answer(41);
  task.start([&task] {
    task.cancel();
    throw std::runtime_error("callback failed");
  });
  EXPECT_TRUE(task.done());
  try {
    task.take_result();
    FAIL() << "take_result should report cancellation";
  } catch (const std::logic_error& error) {
    EXPECT_EQ(std::string{error.what()}, "Task was cancelled");
  }
}

TEST(TaskTest, VoidReentrantCancelThenThrowInCallbackStaysCancelled) {
  bool flag = false;
  auto task = set_flag(flag);
  task.start([&task] {
    task.cancel();
    throw std::runtime_error("callback failed");
  });
  EXPECT_TRUE(task.done());
  try {
    task.take_result();
    FAIL() << "take_result should report cancellation";
  } catch (const std::logic_error& error) {
    EXPECT_EQ(std::string{error.what()}, "Task was cancelled");
  }
}

TEST(TaskTest, ReentrantCancelInCallbackStaysCancelled) {
  int completions = 0;
  auto task = compute_answer(41);
  task.start([&task, &completions] {
    ++completions;
    task.cancel();
  });
  EXPECT_EQ(completions, 1);
  EXPECT_TRUE(task.done());
  try {
    task.take_result();
    FAIL() << "take_result should report cancellation";
  } catch (const std::logic_error& error) {
    EXPECT_EQ(std::string{error.what()}, "Task was cancelled");
  }
}

TEST(TaskTest, VoidReentrantCancelInCallbackStaysCancelled) {
  bool flag = false;
  int completions = 0;
  auto task = set_flag(flag);
  task.start([&task, &completions] {
    ++completions;
    task.cancel();
  });
  EXPECT_EQ(completions, 1);
  EXPECT_TRUE(flag);
  EXPECT_TRUE(task.done());
  try {
    task.take_result();
    FAIL() << "take_result should report cancellation";
  } catch (const std::logic_error& error) {
    EXPECT_EQ(std::string{error.what()}, "Task was cancelled");
  }
}

TEST(TaskTest, CallbackExceptionStoredWhenCallbackThrows) {
  auto task = compute_answer(41);
  task.start([] { throw std::runtime_error("callback failed"); });
  EXPECT_TRUE(task.done());
  try {
    task.take_result();
    FAIL() << "take_result should rethrow the callback exception";
  } catch (const std::runtime_error& error) {
    EXPECT_EQ(std::string{error.what()}, "callback failed");
  }
}

TEST(TaskTest, VoidCallbackExceptionStoredWhenCallbackThrows) {
  bool flag = false;
  auto task = set_flag(flag);
  task.start([] { throw std::runtime_error("callback failed"); });
  EXPECT_TRUE(task.done());
  EXPECT_TRUE(flag);
  try {
    task.take_result();
    FAIL() << "take_result should rethrow the callback exception";
  } catch (const std::runtime_error& error) {
    EXPECT_EQ(std::string{error.what()}, "callback failed");
  }
}

TEST(TaskTest, TaskDestroyedInsideCallbackDoesNotLeakFrame) {
  auto task = std::make_unique<graft::Task<int>>(compute_answer(41));
  task->start([&task] { task.reset(); });
  EXPECT_EQ(task, nullptr);
}

TEST(TaskTest, VoidTaskDestroyedInsideCallbackDoesNotLeakFrame) {
  bool flag = false;
  auto task = std::make_unique<graft::Task<void>>(set_flag(flag));
  task->start([&task] { task.reset(); });
  EXPECT_EQ(task, nullptr);
  EXPECT_TRUE(flag);
}

TEST(TaskTest, TaskDestroyedInsideCallbackThenThrowDoesNotLeakFrame) {
  auto task = std::make_unique<graft::Task<int>>(compute_answer(41));
  task->start([&task] {
    task.reset();
    throw std::runtime_error("callback failed");
  });
  EXPECT_EQ(task, nullptr);
}

}  // namespace

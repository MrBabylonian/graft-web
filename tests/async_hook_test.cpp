#include <algorithm>
#include <coroutine>
#include <cstddef>
#include <expected>
#include <functional>
#include <gtest/gtest.h>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "fake_dom.hpp"
#include "mounted.hpp"
#include "graft/builder.hpp"
#include "graft/component.hpp"
#include "graft/error.hpp"
#include "graft/fetch.hpp"
#include "graft/hooks.hpp"
#include "graft/node.hpp"
#include "graft/pending_work.hpp"
#include "graft/reconciler.hpp"
#include "graft/scope.hpp"
#include "graft/server_renderer.hpp"
#include "graft/task.hpp"

using namespace graft;
using graft::test::Mounted;

namespace {

// Resolves fetch promises by hand: records every parked promise so
// the tests settle them when they choose, and drops parked entries
// when a task is cancelled or destroyed.
class HandMadePromiseSource final : public graft::PromiseSource {
 public:
  void track(std::string_view url, graft::FetchPromise& promise) override {
    parked_promises_.push_back(&promise);
    parked_urls_.emplace_back(url);
  }

  void untrack(graft::FetchPromise& promise) override {
    // Keep the two parked vectors paired: erase the same index from
    // both, so parked_urls() never reports cancelled work.
    const auto iterator = std::find(parked_promises_.begin(), parked_promises_.end(), &promise);
    if (iterator == parked_promises_.end()) {
      return;
    }
    const std::size_t index = static_cast<std::size_t>(iterator - parked_promises_.begin());
    parked_promises_.erase(iterator);
    parked_urls_.erase(parked_urls_.begin() + static_cast<std::ptrdiff_t>(index));
    ++untracked_count_;
  }

  void resolve_last(const std::string& body, int status = 200) {
    parked_promises_.back()->settle(graft::FetchResponse{body, status});
    parked_promises_.pop_back();
    parked_urls_.pop_back();
  }

  void reject_last(const std::string& message) {
    parked_promises_.back()->fail(message);
    parked_promises_.pop_back();
    parked_urls_.pop_back();
  }

  [[nodiscard]] std::size_t parked_count() const noexcept { return parked_promises_.size(); }
  [[nodiscard]] const std::vector<graft::FetchPromise*>& promises() const {
    return parked_promises_;
  }
  [[nodiscard]] const std::vector<std::string>& parked_urls() const { return parked_urls_; }
  [[nodiscard]] int untracked_count() const noexcept { return untracked_count_; }

 private:
  std::vector<graft::FetchPromise*> parked_promises_;
  std::vector<std::string> parked_urls_;
  int untracked_count_{0};
};

// The task factories under test, as named functions so Task<T> binds
// cleanly.

graft::Task<std::string> fetch_body(std::string url) {
  auto response = co_await graft::fetch(std::move(url));
  co_return response.body;
}

graft::Task<std::string> sync_value() { co_return "sync"; }

graft::Task<std::string> throwing_value() {
  throw std::runtime_error("boom");
  co_return "";
}

graft::Task<std::string> empty_message_value() {
  throw std::runtime_error("");
  co_return "";
}

graft::Task<std::string> non_std_exception_value() {
  throw 42;
  co_return "";
}

graft::Task<std::string> render_value() {
  auto response = co_await graft::fetch("/render");
  co_return response.body;
}

// A component whose render body runs a fixed closure, so tests can
// drive render passes without a reconciler.
using RenderBody = std::function<graft::Node()>;

struct RenderHarness {
  explicit RenderHarness(RenderBody render_body)
      : scope(std::make_unique<graft::ComponentScope>(
            std::unique_ptr<graft::ComponentBase>(
                static_cast<graft::ComponentBase*>(
                    new graft::ComponentInstance<RenderBody>(std::move(render_body)))),
            nullptr)) {}

  std::expected<graft::Node, graft::DomError> render() { return scope->render_pass(); }

  std::unique_ptr<graft::ComponentScope> scope;
};

}  // namespace

// Label: behaviour-change — RED on base: `use_task`/`AsyncSnapshot` undeclared (compile failure, not a passing pin); discriminating: factory called once, snapshot pending, suspended on incomplete `PendingWork`, one parked fetch.
TEST(AsyncHook, UseTaskSuspendsUntilTaskCompletes) {
  HandMadePromiseSource source;
  set_fetch_promise_source(source);
  int factory_calls = 0;
  std::optional<AsyncSnapshot<std::string>> seen;
  RenderHarness harness([&] {
    const AsyncSnapshot<std::string> snapshot = use_task(
        [&] { ++factory_calls; return fetch_body("/first"); }, DependencyList(std::string{"/first"}));
    seen = snapshot;  // capture for assertion after render; no EXPECT inside the render body
    return text_node(snapshot.is_pending() ? "pending" : "done");
  });
  ASSERT_TRUE(harness.render().has_value());
  EXPECT_EQ(factory_calls, 1);
  ASSERT_TRUE(seen.has_value());
  EXPECT_TRUE(seen->is_pending());
  EXPECT_FALSE(seen->value.has_value());
  EXPECT_FALSE(seen->error.has_value());
  // The hook suspended itself on a fresh PendingWork (spec §4.2 step 4):
  ASSERT_TRUE(harness.scope->pending_work().has_value());
  EXPECT_FALSE(harness.scope->pending_work()->is_complete());
  EXPECT_EQ(source.parked_count(), 1u);
  ASSERT_FALSE(source.parked_urls().empty());
  EXPECT_EQ(source.parked_urls().back(), "/first");
}

// Label: behaviour-change — RED on base: `use_task`/`AsyncSnapshot` undeclared (compile failure); discriminating: fallback shows first, then resolving the fetch rerenders with the value and `render_count > 1`.
TEST(AsyncHook, UseTaskShowsValueAndRerendersComponent) {
  HandMadePromiseSource source;
  set_fetch_promise_source(source);
  int render_count = 0;
  Mounted mounted{suspense(element("i").child(text_node("loading")).build(),
                         {component_of([&] {
                            ++render_count;
                            const AsyncSnapshot<std::string> snapshot =
                                use_task([&] { return fetch_body("/value"); },
                                         DependencyList(std::string{"/value"}));
                            if (snapshot.is_pending()) {
                              return text_node("pending");
                            }
                            if (snapshot.error.has_value()) {
                              return text_node("error: " + snapshot.error.value());
                            }
                            return element("p")
                                .child(text_node(snapshot.value.value_or("<unset>"))).build();
                          })})};
  ASSERT_TRUE(mounted.mount_result.has_value());
  // FakeDom::describe prints no attributes: tag and text only.
  EXPECT_EQ(mounted.html(), "<main><i>'loading'</i></main>");

  source.resolve_last("hello", 200);
  EXPECT_EQ(mounted.html(), "<main><p>'hello'</p></main>");
  EXPECT_GT(render_count, 1);
}

// Label: behaviour-change — RED on base: `use_task`/`AsyncSnapshot` undeclared (compile failure); discriminating: a rejected/non-2xx fetch shows `404 Not Found` as error text instead of throwing.
TEST(AsyncHook, UseTaskShowsErrorForRejectedFetch) {
  HandMadePromiseSource source;
  set_fetch_promise_source(source);
  Mounted mounted{suspense(element("i").child(text_node("loading")).build(),
                         {component_of([&] {
                            const AsyncSnapshot<std::string> snapshot =
                                use_task([&] { return fetch_body("/missing"); },
                                         DependencyList(std::string{"/missing"}));
                            if (snapshot.is_pending()) {
                              return text_node("pending");
                            }
                            if (snapshot.error.has_value()) {
                              return element("p")
                                  .child(text_node(snapshot.error.value())).build();
                            }
                            return text_node("unexpected");
                          })})};
  ASSERT_TRUE(mounted.mount_result.has_value());
  source.reject_last("404 Not Found");
  EXPECT_EQ(mounted.html(), "<main><p>'404 Not Found'</p></main>");
}

// Label: behaviour-change — RED on base: `use_task`/`AsyncSnapshot` undeclared (compile failure); discriminating: a thrown `std::runtime_error("boom")` is captured as `snapshot.error` and completes pending work.
TEST(AsyncHook, ErrorFromNonFetchExceptionIsCaptured) {
  Mounted mounted{suspense(element("i").child(text_node("loading")).build(),
                         {component_of([] {
                            const AsyncSnapshot<std::string> snapshot =
                                use_task([] { return throwing_value(); }, no_dependencies());
                            if (snapshot.is_pending()) {
                              return text_node("pending");
                            }
                            if (snapshot.error.has_value()) {
                              return element("p")
                                  .child(text_node(snapshot.error.value())).build();
                            }
                            return text_node("unexpected");
                          })})};
  ASSERT_TRUE(mounted.mount_result.has_value());
  EXPECT_EQ(mounted.html(), "<main><p>'boom'</p></main>");
}

// Label: behaviour-change — RED on base: `use_task`/`AsyncSnapshot` undeclared (compile failure); discriminating: a
// `std::runtime_error("")` lands in snapshot.error as "unknown error", not as an empty string.
TEST(AsyncHook, EmptyExceptionMessageUsesUnknownError) {
  Mounted mounted{suspense(element("i").child(text_node("loading")).build(),
                         {component_of([] {
                            const AsyncSnapshot<std::string> snapshot =
                                use_task([] { return empty_message_value(); }, no_dependencies());
                            if (snapshot.is_pending()) {
                              return text_node("pending");
                            }
                            if (snapshot.error.has_value()) {
                              return element("p")
                                  .child(text_node(snapshot.error.value())).build();
                            }
                            return text_node("unexpected");
                          })})};
  ASSERT_TRUE(mounted.mount_result.has_value());
  EXPECT_EQ(mounted.html(), "<main><p>'unknown error'</p></main>");
}

// Label: behaviour-change — RED on base: `use_task`/`AsyncSnapshot` undeclared (compile failure); discriminating: a
// non-`std::exception` throw lands in snapshot.error as "unknown error".
TEST(AsyncHook, NonStdExceptionUsesUnknownError) {
  Mounted mounted{suspense(element("i").child(text_node("loading")).build(),
                         {component_of([] {
                            const AsyncSnapshot<std::string> snapshot =
                                use_task([] { return non_std_exception_value(); }, no_dependencies());
                            if (snapshot.is_pending()) {
                              return text_node("pending");
                            }
                            if (snapshot.error.has_value()) {
                              return element("p")
                                  .child(text_node(snapshot.error.value())).build();
                            }
                            return text_node("unexpected");
                          })})};
  ASSERT_TRUE(mounted.mount_result.has_value());
  EXPECT_EQ(mounted.html(), "<main><p>'unknown error'</p></main>");
}

// Label: behaviour-change — RED on base: `use_task`/`AsyncSnapshot` undeclared (compile failure); discriminating:
// resolving with status 404 (not reject_last) shows the FetchError text as snapshot.error.
TEST(AsyncHook, Non2xxStatusShowsFetchError) {
  HandMadePromiseSource source;
  set_fetch_promise_source(source);
  Mounted mounted{suspense(element("i").child(text_node("loading")).build(),
                         {component_of([&] {
                            const AsyncSnapshot<std::string> snapshot =
                                use_task([&] { return fetch_body("/missing"); },
                                         DependencyList(std::string{"/missing"}));
                            if (snapshot.is_pending()) {
                              return text_node("pending");
                            }
                            if (snapshot.error.has_value()) {
                              return element("p")
                                  .child(text_node(snapshot.error.value())).build();
                            }
                            return text_node("unexpected");
                          })})};
  ASSERT_TRUE(mounted.mount_result.has_value());
  source.resolve_last("", 404);
  EXPECT_EQ(mounted.html(), "<main><p>'fetch failed: status 404 for /missing'</p></main>");
}

// Label: behaviour-change — RED on base: `use_task`/`AsyncSnapshot` undeclared (compile failure); discriminating: dependency change cancels the old task (`untracked_count() == 1`, only `/new` parked) and the stale result never wins.
TEST(AsyncHook, DependencyChangeCancelsOldTaskAndIgnoresStaleResult) {
  HandMadePromiseSource source;
  set_fetch_promise_source(source);
  std::string url = "/old";
  int factory_calls = 0;
  auto make_tree = [&] {
    return suspense(element("i").child(text_node("loading")).build(),
                    {component_of([&] {
                       const AsyncSnapshot<std::string> snapshot = use_task(
                           [&] { ++factory_calls; return fetch_body(url); }, DependencyList(url));
                       if (snapshot.is_pending()) {
                         return text_node("pending");
                       }
                       if (snapshot.error.has_value()) {
                         return text_node("error: " + snapshot.error.value());
                       }
                       return element("p")
                           .child(text_node(snapshot.value.value_or("<unset>"))).build();
                     })});
  };
  Mounted mounted{make_tree()};
  ASSERT_TRUE(mounted.mount_result.has_value());
  EXPECT_EQ(factory_calls, 1);
  EXPECT_EQ(source.parked_count(), 1u);
  ASSERT_FALSE(source.parked_urls().empty());
  EXPECT_EQ(source.parked_urls().back(), "/old");

  url = "/new";
  // There is no Mounted::update(); drive the rerender through the reconciler.
  ASSERT_TRUE(mounted.reconciler.update(make_tree()).has_value());
  EXPECT_EQ(factory_calls, 2);
  // Cancelling the old task destroyed its frame, whose FetchPromise
  // destructor called source.untrack: the stale promise is gone from
  // the vector, so no stale pointer is ever dereferenced here.
  EXPECT_EQ(source.untracked_count(), 1u);
  EXPECT_EQ(source.parked_count(), 1u);  // only the new fetch is parked
  ASSERT_FALSE(source.parked_urls().empty());
  EXPECT_EQ(source.parked_urls().back(), "/new");
  // The boundary still waits on the new work: still the fallback, no
  // stale value, and no late completion can fire (cancel() does not
  // invoke on_complete, and the generation guard would discard it).
  EXPECT_EQ(mounted.html(), "<main><i>'loading'</i></main>");

  source.resolve_last("new-body", 200);  // settles the current (new) task only
  EXPECT_EQ(mounted.html(), "<main><p>'new-body'</p></main>");
}

// Label: behaviour-change — RED on base: `use_task`/`AsyncSnapshot` undeclared (compile failure); discriminating: unchanged dependencies keep `factory_calls == 1`, the same pending-work id, and one parked fetch.
TEST(AsyncHook, SameDependenciesDoNotRestartTask) {
  HandMadePromiseSource source;
  set_fetch_promise_source(source);
  int factory_calls = 0;
  RenderHarness harness([&] {
    const AsyncSnapshot<std::string> snapshot =
        use_task([&] { ++factory_calls; return fetch_body("/stable"); },
                 DependencyList(std::string{"/stable"}));
    return text_node(snapshot.is_pending() ? "pending" : "done");
  });
  // Three renders, same assertions on every pass: pending_work is
  // engaged with the first pending-work id and still incomplete.
  // A non-restart render resets ComponentScope::pending_work_ at the
  // pass start, so engagement only holds if use_task re-suspends the
  // stored work.
  std::size_t first_pending_id = 0;
  for (std::size_t render_pass = 0; render_pass < 3; ++render_pass) {
    ASSERT_TRUE(harness.render().has_value());
    ASSERT_TRUE(harness.scope->pending_work().has_value());
    EXPECT_FALSE(harness.scope->pending_work()->is_complete());
    if (render_pass == 0) {
      first_pending_id = harness.scope->pending_work()->id();
    }
    EXPECT_EQ(harness.scope->pending_work()->id(), first_pending_id);
  }
  EXPECT_EQ(factory_calls, 1);
  EXPECT_EQ(source.parked_count(), 1u);
}

// Label: behaviour-change — RED on base: `use_task`/`AsyncSnapshot` undeclared (compile failure); discriminating: a task completing inside `start()` renders its value with no suspension/fallback flash and no rejected calls.
TEST(AsyncHook, SynchronouslyCompletingTaskDoesNotSuspend) {
  Mounted mounted{suspense(element("i").child(text_node("loading")).build(),
                         {component_of([] {
                            const AsyncSnapshot<std::string> snapshot =
                                use_task([] { return sync_value(); }, no_dependencies());
                            return element("p")
                                .child(text_node(snapshot.value.value_or("<unset>"))).build();
                          })})};
  ASSERT_TRUE(mounted.mount_result.has_value());
  EXPECT_EQ(mounted.html(), "<main><p>'sync'</p></main>");
  EXPECT_TRUE(mounted.dom.rejected_calls().empty());
}

// Label: behaviour-change — RED on base: `use_task`/`AsyncSnapshot` undeclared (compile failure); discriminating: destruction untracks the parked fetch (`parked_count() == 0`) and late completion causes no rerender.
TEST(AsyncHook, UnmountCancelsTaskAndCompletionDoesNotRerender) {
  HandMadePromiseSource source;
  set_fetch_promise_source(source);
  auto render_count = std::make_shared<int>(0);
  int renders_before_unmount = 0;
  {
    Mounted mounted{suspense(element("i").child(text_node("loading")).build(),
                           {component_of([render_count] {
                              ++*render_count;
                              const AsyncSnapshot<std::string> snapshot =
                                  use_task([render_count] {
                                     (void)render_count;
                                     return fetch_body("/gone");
                                   },
                                           DependencyList(std::string{"/gone"}));
                              return text_node(snapshot.is_pending() ? "pending" : "done");
                            })})};
    ASSERT_TRUE(mounted.mount_result.has_value());
    EXPECT_EQ(source.parked_count(), 1u);
    renders_before_unmount = *render_count;
    // Destroying Mounted destroys the Reconciler and ComponentScope,
    // which destroys the Task; the Task destructor destroys its frame
    // through destroy_frame() without calling cancel() or invoking
    // on_complete (unmount cleanup is frame destruction, not cancel()).
  }
  // The frame destruction ran FetchPromise's destructor, which
  // untracked the promise: no stale pointer remains to dereference
  // and no late settle is possible. The weak-pointer completion
  // callback is a no-op because the slot state is gone.
  EXPECT_EQ(source.parked_count(), 0u);
  EXPECT_EQ(source.untracked_count(), 1u);
  EXPECT_EQ(source.promises().size(), 0u);
  // No rerender after destruction: the shared counter is unchanged.
  EXPECT_EQ(*render_count, renders_before_unmount);
}

// Label: behaviour-change — RED on base: `use_task`/`AsyncSnapshot` undeclared (compile failure); discriminating: server render shows the Suspense fallback while the fetch is parked and unsettled.
TEST(AsyncHook, ServerRenderShowsFallbackWhilePending) {
  HandMadePromiseSource source;
  set_fetch_promise_source(source);
  const std::string html = render_to_string(suspense(
      element("i").child(text_node("loading")).build(),
      {component_of([&] {
         const AsyncSnapshot<std::string> snapshot =
             use_task([&] { return render_value(); }, no_dependencies());
         return text_node(snapshot.value.value_or("pending"));
       })}));
  EXPECT_EQ(html, "<!--graft:suspense-fallback--><i>loading</i><!--/graft:suspense-->");
}

// Label: behaviour-change — RED on base: `use_task`/`AsyncSnapshot` undeclared (compile failure); discriminating: server render shows the synchronously completed value between Suspense markers.
TEST(AsyncHook, ServerRenderShowsValueForSynchronouslyCompletingTask) {
  EXPECT_EQ(render_to_string(suspense(
                element("i").child(text_node("loading")).build(),
                {component_of([] {
                   const AsyncSnapshot<std::string> snapshot =
                       use_task([] { return sync_value(); }, no_dependencies());
                   return element("p")
                       .child(text_node(snapshot.value.value_or("pending"))).build();
                 })})),
            "<!--graft:suspense--><p>sync</p><!--/graft:suspense-->");
}

// Label: behaviour-change — RED on base: a throwing factory propagates out of render and leaves incomplete pending work; discriminating: error captured as "factory boom", no suspension, same dependencies keep factory_calls == 1, dependency change retries.
TEST(AsyncHook, FactoryThrowCapturedAsErrorAndRetriedOnDependencyChange) {
  int factory_calls = 0;
  std::string dependency{"/first"};
  std::optional<AsyncSnapshot<std::string>> seen;
  RenderHarness harness([&] {
    const AsyncSnapshot<std::string> snapshot = use_task(
        [&]() -> graft::Task<std::string> {
          ++factory_calls;
          throw std::runtime_error("factory boom");
        },
        DependencyList(dependency));
    seen = snapshot;
    return text_node(snapshot.error.has_value() ? "error" : "pending");
  });
  ASSERT_TRUE(harness.render().has_value());
  EXPECT_EQ(factory_calls, 1);
  ASSERT_TRUE(seen.has_value());
  ASSERT_TRUE(seen->error.has_value());
  EXPECT_EQ(seen->error.value(), "factory boom");
  EXPECT_FALSE(seen->value.has_value());
  EXPECT_FALSE(harness.scope->pending_work().has_value());

  ASSERT_TRUE(harness.render().has_value());
  EXPECT_EQ(factory_calls, 1);
  ASSERT_TRUE(seen.has_value());
  ASSERT_TRUE(seen->error.has_value());
  EXPECT_EQ(seen->error.value(), "factory boom");
  EXPECT_FALSE(harness.scope->pending_work().has_value());

  dependency = "/second";
  ASSERT_TRUE(harness.render().has_value());
  EXPECT_EQ(factory_calls, 2);
  ASSERT_TRUE(seen.has_value());
  ASSERT_TRUE(seen->error.has_value());
  EXPECT_EQ(seen->error.value(), "factory boom");
  EXPECT_FALSE(harness.scope->pending_work().has_value());
}

// Label: behaviour-change — RED on base: a throwing factory propagates out of render; discriminating: an empty factory error message lands in snapshot.error as "unknown error" with no suspension.
TEST(AsyncHook, FactoryThrowWithEmptyMessageUsesUnknownError) {
  int factory_calls = 0;
  std::optional<AsyncSnapshot<std::string>> seen;
  RenderHarness harness([&] {
    const AsyncSnapshot<std::string> snapshot = use_task(
        [&]() -> graft::Task<std::string> {
          ++factory_calls;
          throw std::runtime_error("");
        },
        DependencyList(std::string{"/empty"}));
    seen = snapshot;
    return text_node(snapshot.error.has_value() ? "error" : "pending");
  });
  ASSERT_TRUE(harness.render().has_value());
  EXPECT_EQ(factory_calls, 1);
  ASSERT_TRUE(seen.has_value());
  ASSERT_TRUE(seen->error.has_value());
  EXPECT_EQ(seen->error.value(), "unknown error");
  EXPECT_FALSE(seen->value.has_value());
  EXPECT_FALSE(harness.scope->pending_work().has_value());
}

// Label: behaviour-change — RED on base: a throwing factory propagates out of render; discriminating: a non-std factory throw lands in snapshot.error as "unknown error" with no suspension.
TEST(AsyncHook, FactoryThrowNonStdValueUsesUnknownError) {
  int factory_calls = 0;
  std::optional<AsyncSnapshot<std::string>> seen;
  RenderHarness harness([&] {
    const AsyncSnapshot<std::string> snapshot = use_task(
        [&]() -> graft::Task<std::string> {
          ++factory_calls;
          throw 42;
        },
        DependencyList(std::string{"/non-std"}));
    seen = snapshot;
    return text_node(snapshot.error.has_value() ? "error" : "pending");
  });
  ASSERT_TRUE(harness.render().has_value());
  EXPECT_EQ(factory_calls, 1);
  ASSERT_TRUE(seen.has_value());
  ASSERT_TRUE(seen->error.has_value());
  EXPECT_EQ(seen->error.value(), "unknown error");
  EXPECT_FALSE(seen->value.has_value());
  EXPECT_FALSE(harness.scope->pending_work().has_value());
}

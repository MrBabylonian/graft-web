#include <gtest/gtest.h>

#include <exception>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <typeindex>
#include <utility>
#include <variant>
#include <vector>

#include "fake_dom.hpp"
#include "queued_flush_strategy.hpp"
#include "graft/builder.hpp"
#include "graft/component.hpp"
#include "graft/failure_reporter.hpp"
#include "graft/fake_transport.hpp"
#include "graft/hooks.hpp"
#include "graft/node.hpp"
#include "graft/render.hpp"
#include "graft/scope.hpp"
#include "graft/transport.hpp"

using namespace graft;
using graft::test::FakeDom;
using graft::test::QueuedFlushStrategy;

namespace {

// One message alternative for the hook tests with a hand-written JSON
// codec: the payload is the integer it carries, quoted for wire realism.
struct Ping {
  int sequence{0};

  struct Codec {
    static std::string encode_message(const Ping& message) {
      return "{\"sequence\":" + std::to_string(message.sequence) + "}";
    }
    static std::expected<Ping, graft::DecodeError> decode_message(const std::string& json) {
      const std::string marker = "\"sequence\":";
      const auto value_start = json.find(marker);
      if (value_start == std::string::npos) {
        return std::unexpected{graft::DecodeError{json}};
      }
      const auto digits_start = value_start + marker.size();
      const auto digits_end = json.find('}', digits_start);
      if (digits_end == std::string::npos) {
        return std::unexpected{graft::DecodeError{json}};
      }
      try {
        return Ping{std::stoi(json.substr(digits_start, digits_end - digits_start))};
      } catch (const std::exception&) {
        return std::unexpected{graft::DecodeError{json}};
      }
    }
  };

  static constexpr Codec& codec() {
    static Codec instance;
    return instance;
  }
};

struct Pong {
  int count{0};

  struct Codec {
    static std::string encode_message(const Pong& message) {
      return "{\"count\":" + std::to_string(message.count) + "}";
    }
    static std::expected<Pong, graft::DecodeError> decode_message(const std::string& json) {
      const std::string marker = "\"count\":";
      const auto value_start = json.find(marker);
      if (value_start == std::string::npos) {
        return std::unexpected{graft::DecodeError{json}};
      }
      const auto digits_start = value_start + marker.size();
      const auto digits_end = json.find('}', digits_start);
      if (digits_end == std::string::npos) {
        return std::unexpected{graft::DecodeError{json}};
      }
      try {
        return Pong{std::stoi(json.substr(digits_start, digits_end - digits_start))};
      } catch (const std::exception&) {
        return std::unexpected{graft::DecodeError{json}};
      }
    }
  };

  static constexpr Codec& codec() {
    static Codec instance;
    return instance;
  }
};

using HookMessage = std::variant<Ping, Pong>;

class HookCounterService {
 public:
  using Message = HookMessage;

  void update(Message) {}

  static void register_worker_module() {}
};

static_assert(graft::WorkerService<HookCounterService>);

std::shared_ptr<graft::FakeWorkerTransport> hook_counter_fake() {
  auto fake = std::make_shared<graft::FakeWorkerTransport>();
  fake->set_worker_builder(
      std::type_index(typeid(HookCounterService)),
      [](std::function<void(graft::Envelope)> on_output) {
        auto worker = std::make_unique<graft::FakeWorker>();
        worker->push_output = std::move(on_output);
        return worker;
      });
  return fake;
}

using RenderBody = std::function<Node()>;

struct RenderHarness {
  explicit RenderHarness(RenderBody render_body)
      : scope(std::make_unique<ComponentScope>(
            std::unique_ptr<ComponentBase>(
                static_cast<ComponentBase*>(new ComponentInstance<RenderBody>(std::move(render_body)))),
            nullptr)) {}

  std::expected<Node, DomError> render() { return scope->render_pass(); }

  std::unique_ptr<ComponentScope> scope;
};

}  // namespace

// Label: behaviour-change — RED on base: `use_worker` undeclared (compile failure); discriminating: no spawn until `handle.send`, then exactly one spawn and one received envelope.
TEST(WorkerHook, SendsThroughReturnedHandle) {
  auto fake = hook_counter_fake();
  graft::WorkerClient<HookCounterService>::Handle handle;
  RenderHarness harness([&fake, &handle] {
    handle = use_worker<HookCounterService, Ping, Pong>(fake, [](HookMessage) {});
    return text_node("body");
  });
  ASSERT_TRUE(harness.render().has_value());
  EXPECT_TRUE(fake->spawn_records().empty());
  handle.send(Ping{4});
  ASSERT_EQ(fake->spawn_records().size(), 1u);
  ASSERT_EQ(fake->workers()[0]->received.size(), 1u);
  EXPECT_EQ(fake->workers()[0]->received[0].variant_index, 0u);
  EXPECT_EQ(fake->workers()[0]->received[0].payload, "{\"sequence\":4}");
}

// Label: behaviour-change — RED on base: `use_worker` undeclared (compile failure); discriminating: two renders spawn nothing.
TEST(WorkerHook, NoSpawnUntilFirstSend) {
  auto fake = hook_counter_fake();
  RenderHarness harness([&fake] {
    use_worker<HookCounterService, Ping, Pong>(fake, [](HookMessage) {});
    return text_node("body");
  });
  ASSERT_TRUE(harness.render().has_value());
  ASSERT_TRUE(harness.render().has_value());
  EXPECT_TRUE(fake->spawn_records().empty());
}

// Label: behaviour-change — RED on base: `use_worker` undeclared (compile failure); discriminating: broadcast output decodes to `Pong{5}` and invokes the latest (version 2) callback once.
TEST(WorkerHook, OutputDecodesAndInvokesLatestCallback) {
  auto fake = hook_counter_fake();
  std::vector<Pong> seen;
  bool latest_seen = false;
  int callback_version = 1;
  graft::WorkerClient<HookCounterService>::Handle handle;
  RenderHarness harness([&fake, &handle, &seen, &latest_seen, &callback_version] {
    handle = use_worker<HookCounterService, Ping, Pong>(
        fake, [&seen, &latest_seen, callback_version](HookMessage message) {
          if (const auto* pong = std::get_if<Pong>(&message)) {
            seen.push_back(*pong);
            if (callback_version == 2) latest_seen = true;
          }
        });
    return text_node("body");
  });
  ASSERT_TRUE(harness.render().has_value());
  handle.send(Ping{1});
  callback_version = 2;
  ASSERT_TRUE(harness.render().has_value());
  // Broadcast push: connection 0, client 0 reaches every live client once.
  fake->workers()[0]->push_output(graft::Envelope{1, "{\"count\":5}", 0, 0});
  ASSERT_EQ(seen.size(), 1u);
  EXPECT_EQ(seen[0].count, 5);
  EXPECT_TRUE(latest_seen);
}

// Label: behaviour-change — RED on base: `use_worker` undeclared (compile failure); discriminating: malformed output reports once, invokes no callback and schedules no rerender (after the echoed-Ping baseline reset).
TEST(WorkerHook, DecodeFailureReportsAndDoesNotInvokeCallback) {
  // The fake worker echoes every send through the installed listener
  // (its push_output is the spawn sink), so handle.send(Ping{1})
  // itself delivers a valid Ping, invokes the callback once and queues
  // one rerender. Pin that baseline and flush it, then reset the
  // counters before injecting the malformed output, so the assertions
  // below measure only the malformed delivery: no callback, no rerender
  // scheduled through the queued flush strategy, one failure report.
  auto fake = hook_counter_fake();
  int callback_count = 0;
  int render_count = 0;
  std::vector<graft::Failure> reported;
  graft::WorkerClient<HookCounterService>::Handle handle;
  auto make_component = [&fake, &handle, &callback_count, &render_count] {
    return std::make_unique<ComponentInstance<std::function<Node()>>>(
        std::function<Node()>([&fake, &handle, &callback_count, &render_count] {
          ++render_count;
          handle = use_worker<HookCounterService, Ping, Pong>(
              fake, [&callback_count](HookMessage) { ++callback_count; });
          return text_node("body");
        }));
  };
  FakeDom fake_dom;
  auto parent = fake_dom.create_element("main", std::nullopt);
  ASSERT_TRUE(parent.has_value());
  QueuedFlushStrategy queued;
  auto root = RenderRoot::create(
      fake_dom,
      Node{ComponentNode{.construct_component =
                             std::function<std::unique_ptr<ComponentBase>()>(make_component)}},
      *parent);
  ASSERT_TRUE(root.has_value());
  ASSERT_EQ(render_count, 1);
  handle.send(Ping{1});
  EXPECT_EQ(callback_count, 1);  // baseline: the echoed Ping
  queued.run_pending();
  callback_count = 0;
  const int renders_before = render_count;
  graft::set_failure_callback([&reported](const graft::Failure& failure) {
    reported.push_back(failure);
  });
  struct FailureCallbackReset {
    ~FailureCallbackReset() { graft::reset_failure_callback(); }
  } failure_callback_reset;
  fake->workers()[0]->push_output(graft::Envelope{1, "{\"wrong\":1}", 0, 0});
  queued.run_pending();
  EXPECT_EQ(callback_count, 0);
  EXPECT_EQ(render_count, renders_before);
  ASSERT_EQ(reported.size(), 1u);
  EXPECT_FALSE(reported[0].is_fatal);
  EXPECT_EQ(reported[0].message, "worker message decode failed: {\"wrong\":1}");
}

// Label: behaviour-change — RED on base: `use_worker` undeclared (compile failure); discriminating: a pushed `Pong` rerenders exactly once after `run_pending()`.
TEST(WorkerHook, OutputSchedulesRerender) {
  // RenderRoot + QueuedFlushStrategy, mirroring Hooks.UseRerenderTriggersRerender
  // (tests/hooks_test.cpp:454-484). The component stores the handle and
  // counts renders; pushing a Pong must re-render once after run_pending().
  // fake_transport is a shared_ptr defined BEFORE make_component and
  // captured by value in both the factory and the render lambda.
  auto fake_transport = hook_counter_fake();
  int render_count = 0;
  graft::WorkerClient<HookCounterService>::Handle handle;
  auto make_component = [fake_transport, &render_count, &handle] {
    return std::make_unique<ComponentInstance<std::function<Node()>>>(
        std::function<Node()>([fake_transport, &render_count, &handle] {
          ++render_count;
          handle = use_worker<HookCounterService, Ping, Pong>(
              fake_transport, [](HookMessage) {});
          return text_node("body");
        }));
  };
  FakeDom fake_dom;
  auto parent = fake_dom.create_element("main", std::nullopt);
  ASSERT_TRUE(parent.has_value());
  QueuedFlushStrategy queued;
  auto root = RenderRoot::create(
      fake_dom,
      Node{ComponentNode{.construct_component =
                             std::function<std::unique_ptr<ComponentBase>()>(make_component)}},
      *parent);
  ASSERT_TRUE(root.has_value());
  EXPECT_EQ(render_count, 1);
  // The fake worker echoes every send through the installed listener, so
  // handle.send queues a baseline rerender. Flush it and reset the counter
  // before pushing the Pong, so the assertion measures only the Pong.
  handle.send(Ping{1});
  queued.run_pending();
  ASSERT_EQ(fake_transport->workers().size(), 1u);
  render_count = 0;
  fake_transport->workers()[0]->push_output(graft::Envelope{1, "{\"count\":2}", 0, 0});
  EXPECT_EQ(render_count, 0);
  queued.run_pending();
  EXPECT_EQ(render_count, 1);
}

// Label: behaviour-change — RED on base: `use_worker` undeclared (compile failure); discriminating: after scope/handle destruction the next mount spawns a fresh worker (2 spawns total).
TEST(WorkerHook, UnmountReleasesHandleAndNextMountSpawnsFreshWorker) {
  auto fake = hook_counter_fake();
  {
    graft::WorkerClient<HookCounterService>::Handle handle;
    RenderHarness harness([&fake, &handle] {
      handle = use_worker<HookCounterService, Ping, Pong>(fake, [](HookMessage) {});
      return text_node("body");
    });
    ASSERT_TRUE(harness.render().has_value());
    handle.send(Ping{1});
    EXPECT_EQ(fake->spawn_records().size(), 1u);
  }
  // Scope and the returned handle are gone: the next mount spawns fresh.
  graft::WorkerClient<HookCounterService>::Handle next_handle;
  RenderHarness next_harness([&fake, &next_handle] {
    next_handle = use_worker<HookCounterService, Ping, Pong>(fake, [](HookMessage) {});
    return text_node("body");
  });
  ASSERT_TRUE(next_harness.render().has_value());
  next_handle.send(Ping{2});
  EXPECT_EQ(fake->spawn_records().size(), 2u);
}

// Label: behaviour-change — RED on base: `use_worker` undeclared (compile failure); discriminating: a kept handle copy still sends on the same worker after its scope is gone (1 spawn, 2 received).
TEST(WorkerHook, HandleCopyOutlivesScopeAndSends) {
  auto fake = hook_counter_fake();
  graft::WorkerClient<HookCounterService>::Handle kept;
  {
    RenderHarness harness([&fake, &kept] {
      kept = use_worker<HookCounterService, Ping, Pong>(fake, [](HookMessage) {});
      return text_node("body");
    });
    ASSERT_TRUE(harness.render().has_value());
    kept.send(Ping{1});
  }
  // The scope is gone but the kept copy still owns a live client.
  kept.send(Ping{2});
  ASSERT_EQ(fake->spawn_records().size(), 1u);
  EXPECT_EQ(fake->workers()[0]->received.size(), 2u);
}

// Label: behaviour-change — RED on base: `use_worker` undeclared (compile failure); discriminating: two Shared hook slots share one cached client/worker, and a third mount after both scopes die spawns fresh.
TEST(WorkerHook, SharedHookClientsShareOneWorker) {
  // Two hook slots on the same transport, service and Shared sharing
  // acquire the one cached WorkerClient, hence one spawn. Destroying
  // both scopes releases the cache entry, so a third mount creates a
  // fresh client and spawns a second worker.
  auto fake = hook_counter_fake();
  {
    graft::WorkerClient<HookCounterService>::Handle first_handle;
    graft::WorkerClient<HookCounterService>::Handle second_handle;
    RenderHarness first([&fake, &first_handle] {
      first_handle = use_worker<HookCounterService, Ping, Pong>(
          fake, [](HookMessage) {}, graft::WorkerSharing::Shared);
      return text_node("body");
    });
    RenderHarness second([&fake, &second_handle] {
      second_handle = use_worker<HookCounterService, Ping, Pong>(
          fake, [](HookMessage) {}, graft::WorkerSharing::Shared);
      return text_node("body");
    });
    ASSERT_TRUE(first.render().has_value());
    ASSERT_TRUE(second.render().has_value());
    first_handle.send(Ping{1});
    second_handle.send(Ping{2});
    EXPECT_EQ(fake->spawn_records().size(), 1u);
    EXPECT_EQ(fake->workers()[0]->received.size(), 2u);
  }
  graft::WorkerClient<HookCounterService>::Handle third_handle;
  RenderHarness third([&fake, &third_handle] {
    third_handle = use_worker<HookCounterService, Ping, Pong>(
        fake, [](HookMessage) {}, graft::WorkerSharing::Shared);
    return text_node("body");
  });
  ASSERT_TRUE(third.render().has_value());
  third_handle.send(Ping{3});
  EXPECT_EQ(fake->spawn_records().size(), 2u);
  EXPECT_EQ(fake->workers()[1]->received.size(), 1u);
}

// Label: behaviour-change — RED on base: `use_worker` undeclared (compile failure); discriminating: two Dedicated hook slots spawn separate workers (2 spawns, one received each).
TEST(WorkerHook, DedicatedHookClientsSpawnSeparateWorkers) {
  // One Dedicated cache entry, but ensure_client_connection spawns
  // one worker per client id, so the two hook slots still get
  // separate workers.
  auto fake = hook_counter_fake();
  graft::WorkerClient<HookCounterService>::Handle first_handle;
  graft::WorkerClient<HookCounterService>::Handle second_handle;
  RenderHarness first([&fake, &first_handle] {
    first_handle = use_worker<HookCounterService, Ping, Pong>(
        fake, [](HookMessage) {}, graft::WorkerSharing::Dedicated);
    return text_node("body");
  });
  RenderHarness second([&fake, &second_handle] {
    second_handle = use_worker<HookCounterService, Ping, Pong>(
        fake, [](HookMessage) {}, graft::WorkerSharing::Dedicated);
    return text_node("body");
  });
  ASSERT_TRUE(first.render().has_value());
  ASSERT_TRUE(second.render().has_value());
  first_handle.send(Ping{1});
  second_handle.send(Ping{2});
  EXPECT_EQ(fake->spawn_records().size(), 2u);
  EXPECT_EQ(fake->workers()[0]->received.size(), 1u);
  EXPECT_EQ(fake->workers()[1]->received.size(), 1u);
}

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

#include "fake_dom.hpp"
#include "queued_flush_strategy.hpp"
#include "graft/builder.hpp"
#include "graft/reconciler.hpp"
#include "graft/component.hpp"
#include "graft/context.hpp"
#include "graft/hooks.hpp"
#include "graft/node.hpp"
#include "graft/render.hpp"
#include "graft/scope.hpp"
#include "graft/scheduler.hpp"
#include "graft/state.hpp"

using namespace graft;
using graft::test::FakeDom;
using graft::test::QueuedFlushStrategy;

namespace {

// A component whose render body runs a fixed closure, so tests
// can drive render passes without a reconciler.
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

TEST(Hooks, EffectWithNoDependenciesRunsOnce) {
  int run_count = 0;
  RenderHarness harness([&run_count] {
    use_effect([&run_count] -> EffectBody {
      return EffectBody{.run = [&run_count] { ++run_count; }};
    }, no_dependencies());
    return text_node("body");
  });

  ASSERT_TRUE(harness.render().has_value());
  ASSERT_TRUE(harness.render().has_value());
  ASSERT_TRUE(harness.render().has_value());
  EXPECT_EQ(run_count, 1);
}

TEST(Hooks, EffectRerunsOnlyWhenDependenciesChange) {
  int run_count = 0;
  int dependency = 0;
  RenderHarness harness([&run_count, &dependency] {
    use_effect([&run_count] -> EffectBody {
      return EffectBody{.run = [&run_count] { ++run_count; }};
    }, DependencyList(dependency));
    return text_node("body");
  });

  ASSERT_TRUE(harness.render().has_value());
  EXPECT_EQ(run_count, 1);

  // Same dependency value: the effect does not run again.
  ASSERT_TRUE(harness.render().has_value());
  EXPECT_EQ(run_count, 1);

  dependency = 1;
  ASSERT_TRUE(harness.render().has_value());
  EXPECT_EQ(run_count, 2);
}

TEST(Hooks, EffectDependenciesComparePerEntryWithEquality) {
  int run_count = 0;
  std::string text_dependency = "a";
  int number_dependency = 0;
  RenderHarness harness([&run_count, &text_dependency, &number_dependency] {
    use_effect([&run_count] -> EffectBody {
      return EffectBody{.run = [&run_count] { ++run_count; }};
    }, DependencyList(text_dependency, number_dependency));
    return text_node("body");
  });

  ASSERT_TRUE(harness.render().has_value());
  EXPECT_EQ(run_count, 1);

  // One entry changed: the effect runs.
  number_dependency = 7;
  ASSERT_TRUE(harness.render().has_value());
  EXPECT_EQ(run_count, 2);

  // Nothing changed: it does not.
  ASSERT_TRUE(harness.render().has_value());
  EXPECT_EQ(run_count, 2);

  text_dependency = "b";
  ASSERT_TRUE(harness.render().has_value());
  EXPECT_EQ(run_count, 3);
}

TEST(Hooks, EffectCleanupRunsBeforeRerunAndOnDestruction) {
  std::vector<std::string> events;
  int dependency = 1;
  RenderHarness harness([&events, &dependency] {
    use_effect(
        [&events] -> EffectBody {
          return EffectBody{.run = [&events] { events.push_back("run"); },
                            .cleanup = [&events] { events.push_back("cleanup"); }};
        },
        DependencyList(dependency));
    return text_node("body");
  });

  ASSERT_TRUE(harness.render().has_value());
  EXPECT_EQ(events, std::vector<std::string>{"run"});

  // Same dependency: no cleanup, no run.
  ASSERT_TRUE(harness.render().has_value());
  EXPECT_EQ(events, std::vector<std::string>{"run"});

  // Changed dependency: cleanup runs, then the body.
  dependency = 2;
  ASSERT_TRUE(harness.render().has_value());
  EXPECT_EQ(events, (std::vector<std::string>{"run", "cleanup", "run"}));
}

TEST(Hooks, EffectCleanupRunsOnScopeDestruction) {
  std::vector<std::string> events;
  {
    RenderHarness harness([&events] {
      use_effect([&events] -> EffectBody {
        return EffectBody{
            .run = nullptr, .cleanup = [&events] { events.push_back("cleanup"); }};
      }, no_dependencies());
      return text_node("body");
    });
    ASSERT_TRUE(harness.render().has_value());
  }
  EXPECT_EQ(events, (std::vector<std::string>{"cleanup"}));
}

TEST(Hooks, AlwaysEffectRunsEveryRender) {
  int run_count = 0;
  RenderHarness harness([&run_count] {
    use_effect([&run_count] -> EffectBody {
      ++run_count;
      return EffectBody{};
    });
    return text_node("body");
  });

  ASSERT_TRUE(harness.render().has_value());
  ASSERT_TRUE(harness.render().has_value());
  EXPECT_EQ(run_count, 2);
}

TEST(Hooks, UseRefPersistsValueWithoutRedraw) {
  int counter = 0;
  RenderHarness harness([&counter] {
    auto count_ref = use_ref<int>([] { return 0; });
    ++*count_ref;
    counter = *count_ref;
    return text_node("body");
  });

  ASSERT_TRUE(harness.render().has_value());
  EXPECT_EQ(counter, 1);
  ASSERT_TRUE(harness.render().has_value());
  EXPECT_EQ(counter, 2);
}

TEST(Hooks, UseRefKeepsValueAliveAcrossRenders) {
  std::shared_ptr<std::string> observed;
  RenderHarness harness([&observed] {
    auto message_ref = use_ref<std::string>([] { return std::string{"kept"}; });
    observed = message_ref.get();
    return text_node("body");
  });

  ASSERT_TRUE(harness.render().has_value());
  ASSERT_TRUE(harness.render().has_value());
  EXPECT_EQ(*observed, "kept");
  EXPECT_EQ(observed.use_count() >= 1, true);
}

TEST(Hooks, ElementRefAttachesOnMountAndClearsOnRemoval) {
  FakeDom fake_dom;
  const auto root_result = fake_dom.create_element("div", std::nullopt);
  ASSERT_TRUE(root_result.has_value());

  ElementRef input_ref;
  Reconciler reconciler{fake_dom};
  Node tree = element("div")
                   .element_ref(input_ref)
                   .child(text_node("hello"))
                   .build();
  ASSERT_TRUE(reconciler.mount(tree, *root_result).has_value());
  ASSERT_TRUE(input_ref.get().has_value());
  const DomNodeId attached = *input_ref.get();

  ASSERT_TRUE(reconciler.remove());
  EXPECT_FALSE(input_ref.get().has_value());
  (void)attached;
}

TEST(Hooks, PortalMountsContentAtTargetNode) {
  FakeDom fake_dom;
  const auto root_result = fake_dom.create_element("div", std::nullopt);
  const auto portal_host_result = fake_dom.create_element("section", std::nullopt);
  ASSERT_TRUE(root_result.has_value());
  ASSERT_TRUE(portal_host_result.has_value());

  Reconciler reconciler{fake_dom};
  Node tree = element("div")
                   .child(text_node("local"))
                   .child(portal(text_node("portal content"), *portal_host_result))
                   .build();
  ASSERT_TRUE(reconciler.mount(tree, *root_result).has_value());

  const auto* root_node = fake_dom.find_node(*root_result);
  const auto* host_node = fake_dom.find_node(*portal_host_result);
  ASSERT_NE(root_node, nullptr);
  ASSERT_NE(host_node, nullptr);
  EXPECT_EQ(host_node->child_ids.size(), 1);
  const auto* portal_text = fake_dom.find_node(host_node->child_ids.front());
  ASSERT_NE(portal_text, nullptr);
  EXPECT_EQ(portal_text->text_content, "portal content");
}

TEST(Context, ConsumerBelowProviderReadsValue) {
  std::optional<int> seen;
  RenderHarness provider_harness([] {
    provide_context<int>(ComponentScope::current(), 42);
    return text_node("provider");
  });
  ASSERT_TRUE(provider_harness.render().has_value());

  // A consumer whose parent is the provider's scope reads 42.
  ComponentScope* provider_scope = provider_harness.scope.get();
  RenderHarness consumer_harness([&seen] {
    seen = use_context<int>();
    return text_node("consumer");
  });
  consumer_harness.scope->set_parent(provider_scope);
  ASSERT_TRUE(consumer_harness.render().has_value());
  EXPECT_EQ(seen, 42);
}

TEST(Context, ConsumerWithoutProviderReadsNothing) {
  std::optional<int> seen = std::nullopt;
  bool rendered = false;
  RenderHarness consumer_harness([&seen, &rendered] {
    seen = use_context<int>();
    rendered = true;
    return text_node("consumer");
  });
  ASSERT_TRUE(consumer_harness.render().has_value());
  EXPECT_TRUE(rendered);
  EXPECT_FALSE(seen.has_value());
}

TEST(Context, ConsumerReadsNearestProviderOnly) {
  std::optional<std::string> seen;
  RenderHarness outer_harness([] {
    provide_context<std::string>(ComponentScope::current(), std::string{"outer"});
    return text_node("outer");
  });
  ASSERT_TRUE(outer_harness.render().has_value());

  RenderHarness middle_harness([] {
    provide_context<std::string>(ComponentScope::current(), std::string{"middle"});
    return text_node("middle");
  });
  middle_harness.scope->set_parent(outer_harness.scope.get());
  ASSERT_TRUE(middle_harness.render().has_value());

  RenderHarness consumer_harness([&seen] {
    seen = use_context<std::string>();
    return text_node("consumer");
  });
  consumer_harness.scope->set_parent(middle_harness.scope.get());
  ASSERT_TRUE(consumer_harness.render().has_value());
  EXPECT_EQ(seen, "middle");
}

TEST(Context, ProviderValueChangeReachesConsumerOnNextRender) {
  int provider_value = 1;
  std::optional<int> seen;

  RenderHarness provider_harness([&provider_value] {
    provide_context<int>(ComponentScope::current(), provider_value);
    return text_node("provider");
  });
  ASSERT_TRUE(provider_harness.render().has_value());

  RenderHarness consumer_harness([&seen] {
    seen = use_context<int>();
    return text_node("consumer");
  });
  consumer_harness.scope->set_parent(provider_harness.scope.get());
  ASSERT_TRUE(consumer_harness.render().has_value());
  EXPECT_EQ(seen, 1);

  provider_value = 2;
  ASSERT_TRUE(provider_harness.render().has_value());
  ASSERT_TRUE(consumer_harness.render().has_value());
  EXPECT_EQ(seen, 2);
}
TEST(Hooks, UseMemoRecomputesOnlyWhenDependenciesChange) {
  int compute_count{0};
  int dependency{0};
  std::optional<int> last_memo;
  RenderHarness harness([&compute_count, &dependency, &last_memo] {
    auto memo = use_memo<int>(
        [&] {
          ++compute_count;
          return dependency * 2;
        },
        DependencyList{dependency});
    last_memo = *memo;
    return text_node("body");
  });

  ASSERT_TRUE(harness.render().has_value());
  EXPECT_EQ(compute_count, 1);
  EXPECT_EQ(*last_memo, 0);

  // Same dependency value: the memo is reused, no recompute.
  ASSERT_TRUE(harness.render().has_value());
  EXPECT_EQ(compute_count, 1);

  dependency = 3;
  ASSERT_TRUE(harness.render().has_value());
  EXPECT_EQ(compute_count, 2);
  EXPECT_EQ(*last_memo, 6);
}

TEST(Hooks, UseCallbackKeepsStoredCallbackUntilDependenciesChange) {
  int render_number{0};
  int dependency{0};
  std::function<int(int)> memoized_callback;
  RenderHarness harness([&render_number, &dependency, &memoized_callback] {
    ++render_number;
    memoized_callback = use_callback<int>(
        [render_number](int value) { return value + render_number; },
        DependencyList{dependency});
    return text_node("body");
  });

  ASSERT_TRUE(harness.render().has_value());
  EXPECT_EQ(memoized_callback(10), 11);

  // Unchanged dependencies: the callback stored by render 1 is kept,
  // so the body captured by render 2 is ignored.
  ASSERT_TRUE(harness.render().has_value());
  EXPECT_EQ(memoized_callback(10), 11);

  // Changed dependencies: the stored callback is replaced by the one
  // built in render 3.
  dependency = 1;
  ASSERT_TRUE(harness.render().has_value());
  EXPECT_EQ(memoized_callback(10), 13);
}

TEST(Hooks, UseCallbackKeepsTheValuesItWasBuiltWith) {
  int dependency{0};
  std::function<int(int)> memoized_callback;
  RenderHarness harness([&dependency, &memoized_callback] {
    memoized_callback = use_callback<int>(
        [built_with = dependency](int added) { return built_with + added; },
        DependencyList{dependency});
    return text_node("body");
  });

  ASSERT_TRUE(harness.render().has_value());

  // The dependency moves on without a re-render: the callback keeps
  // the value it was built with.
  dependency = 5;
  EXPECT_EQ(memoized_callback(1), 1);

  ASSERT_TRUE(harness.render().has_value());
  EXPECT_EQ(memoized_callback(1), 6);
}

TEST(Hooks, UseReducerDispatchesActionsAndRerenders) {
  struct CounterState {
    int count{0};
  };

  struct CounterAction {
    enum class Kind { Increment, Double };
    Kind kind;
  };

  const auto apply_action = [](const CounterState& state, CounterAction action) {
    switch (action.kind) {
      case CounterAction::Kind::Increment:
        return CounterState{state.count + 1};
      case CounterAction::Kind::Double:
        return CounterState{state.count * 2};
    }
    return state;
  };

  struct TestState {
    Reducer<CounterState, CounterAction> handle;
    int dispatch_renders{0};
  } test_state;

  auto make_component = [&test_state, apply_action] {
    return std::make_unique<ComponentInstance<std::function<Node()>>>(
        std::function<Node()>([&test_state, apply_action] {
          ++test_state.dispatch_renders;
          test_state.handle = use_reducer<CounterAction>(apply_action, CounterState{0});
          return text_node("count " + std::to_string(test_state.handle.get().count));
        }));
  };

  FakeDom fake_dom;
  auto parent_result = fake_dom.create_element("main", std::nullopt);
  ASSERT_TRUE(parent_result.has_value());
  QueuedFlushStrategy queued;
  auto root_result = RenderRoot::create(
      fake_dom,
      Node{ComponentNode{
          .construct_component = std::function<std::unique_ptr<ComponentBase>()>(make_component)}},
      *parent_result);
  ASSERT_TRUE(root_result.has_value());
  EXPECT_EQ(test_state.dispatch_renders, 1);
  EXPECT_EQ(fake_dom.describe(*parent_result), "<main>'count 0'</main>");

  test_state.handle.dispatch(CounterAction{CounterAction::Kind::Increment});
  queued.run_pending();
  EXPECT_EQ(test_state.handle.get().count, 1);
  EXPECT_EQ(test_state.dispatch_renders, 2);
  EXPECT_EQ(fake_dom.describe(*parent_result), "<main>'count 1'</main>");

  test_state.handle.dispatch(CounterAction{CounterAction::Kind::Double});
  queued.run_pending();
  EXPECT_EQ(test_state.handle.get().count, 2);
  EXPECT_EQ(test_state.dispatch_renders, 3);
  EXPECT_EQ(fake_dom.describe(*parent_result), "<main>'count 2'</main>");
}

TEST(Hooks, UseRerenderTriggersRerender) {
  struct TestState {
    std::function<void()> force_handle;
    int render_count{0};
  } test_state;

  auto make_component = [&test_state] {
    return std::make_unique<ComponentInstance<std::function<Node()>>>(
        std::function<Node()>([&test_state] {
          ++test_state.render_count;
          test_state.force_handle = use_rerender();
          return text_node("body");
        }));
  };

  FakeDom fake_dom;
  auto parent_result = fake_dom.create_element("main", std::nullopt);
  ASSERT_TRUE(parent_result.has_value());
  QueuedFlushStrategy queued;
  auto root_result = RenderRoot::create(
      fake_dom,
      Node{ComponentNode{
          .construct_component = std::function<std::unique_ptr<ComponentBase>()>(make_component)}},
      *parent_result);
  ASSERT_TRUE(root_result.has_value());
  EXPECT_EQ(test_state.render_count, 1);

  test_state.force_handle();
  queued.run_pending();
  EXPECT_EQ(test_state.render_count, 2);
}

namespace {

int add(int total, int amount) { return total + amount; }

}  // namespace

// The dependency is declared inside the render function, so it is
// gone by the time the effect compares it: the list needs its own copy.
TEST(Hooks, EffectDependenciesMayBeLocalToTheRender) {
  int run_count = 0;
  int version = 1;
  RenderHarness harness([&run_count, &version] {
    const std::string label = "a label too long to be stored inline " + std::to_string(version);
    use_effect([&run_count] -> EffectBody {
      return EffectBody{.run = [&run_count] { ++run_count; }};
    }, DependencyList(label));
    return text_node("body");
  });

  ASSERT_TRUE(harness.render().has_value());
  ASSERT_TRUE(harness.render().has_value());
  EXPECT_EQ(run_count, 1);
  version = 2;
  ASSERT_TRUE(harness.render().has_value());
  EXPECT_EQ(run_count, 2);
}

TEST(Hooks, ARerunEffectSeesTheValuesOfItsOwnRender) {
  std::vector<int> seen;
  int version = 1;
  RenderHarness harness([&seen, &version] {
    use_effect(
        [&seen, current = version] -> EffectBody {
          return EffectBody{.run = [&seen, current] { seen.push_back(current); },
                            .cleanup = [&seen, current] { seen.push_back(-current); }};
        },
        DependencyList(version));
    return text_node("body");
  });

  ASSERT_TRUE(harness.render().has_value());
  version = 2;
  ASSERT_TRUE(harness.render().has_value());

  // The old cleanup sees the old value, the new run the new one.
  EXPECT_EQ(seen, (std::vector<int>{1, -1, 2}));
}

TEST(Hooks, AnEffectWithoutADependencyListSeesTheValuesOfEveryRender) {
  std::vector<int> seen;
  int version = 1;
  RenderHarness harness([&seen, &version] {
    use_effect([&seen, current = version] -> EffectBody {
      return EffectBody{.run = [&seen, current] { seen.push_back(current); }};
    });
    return text_node("body");
  });

  ASSERT_TRUE(harness.render().has_value());
  version = 2;
  ASSERT_TRUE(harness.render().has_value());

  EXPECT_EQ(seen, (std::vector<int>{1, 2}));
}

TEST(Hooks, HandlesKeptAfterTheirComponentIsGoneDoNotReachIt) {
  State<int> state;
  std::function<void()> force;
  Reducer<int, int> reducer;
  {
    RenderHarness harness([&state, &force, &reducer] {
      state = use_state<int>(0);
      force = use_rerender();
      reducer = use_reducer<int>(&add, 0);
      return text_node("body");
    });
    ASSERT_TRUE(harness.render().has_value());
  }

  state.set(1);
  force();
  reducer.dispatch(2);

  EXPECT_EQ(state.get(), 1);
  EXPECT_EQ(reducer.get(), 2);
}

namespace {

struct Tally {
  explicit Tally(int count) : count{count} {}
  int count;
};

Tally add_to_tally(const Tally& tally, int amount) { return Tally{tally.count + amount}; }

}  // namespace

TEST(Hooks, UseReducerAcceptsAStateWithoutADefaultConstructor) {
  Reducer<Tally, int> tally;
  RenderHarness harness([&tally] {
    tally = use_reducer<int>(&add_to_tally, Tally{1});
    return text_node("body");
  });
  ASSERT_TRUE(harness.render().has_value());

  tally.dispatch(2);

  EXPECT_EQ(tally.get().count, 3);
}

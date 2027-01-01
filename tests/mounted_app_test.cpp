// MountedApp: the owner of a mounted app. Mounting clears the host,
// updates reconcile in place, and the app leaves the host when the
// handle is destroyed or dropped.
#include <gtest/gtest.h>

#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "fake_dom.hpp"
#include "graft/component.hpp"
#include "graft/mounted_app.hpp"
#include "graft/builder.hpp"
#include "graft/reconciler.hpp"
#include "graft/hooks.hpp"
#include "graft/state.hpp"

using namespace graft;
using graft::test::FakeDom;

namespace {

Node app_tree(std::string label) {
  return element("div").attribute("class", "app").child(text_node(label)).build();
}

struct MountedCounterProps {
  int start{0};
  std::string label;
};

Node mounted_counter_view(MountedCounterProps props) {
  const State<int> count = use_state<int>(props.start);
  return element("div")
      .child(element("button")
                 .event("click", [count] { count.set(count.get() + 1); })
                 .child(text_node(props.label))
                 .build())
      .child(text_node(std::to_string(count.get())))
      .build();
}

Node mounted_counters(std::string first_label, std::string second_label, int first_start,
                      int second_start) {
  return element("div")
      .child(component<MountedCounterProps>(
          &mounted_counter_view,
          MountedCounterProps{.start = first_start, .label = std::move(first_label)}))
      .child(component<MountedCounterProps>(
          &mounted_counter_view,
          MountedCounterProps{.start = second_start, .label = std::move(second_label)}))
      .build();
}

// A host that already holds markup from before the app mounted.
DomNodeId host_with_loading_markup(FakeDom& dom) {
  const DomNodeId host = *dom.create_element("main", std::nullopt);
  const DomNodeId loading = *dom.create_element("p", std::nullopt);
  const DomNodeId loading_text = *dom.create_text("loading");
  EXPECT_TRUE(dom.append_child(loading, loading_text).has_value());
  EXPECT_TRUE(dom.append_child(host, loading).has_value());
  EXPECT_TRUE(dom.append_child(host, *dom.create_text("stale")).has_value());
  return host;
}

}  // namespace

TEST(MountedApp, MountClearsExistingHostChildren) {
  FakeDom dom;
  const DomNodeId host = host_with_loading_markup(dom);
  auto app = MountedApp::mount(dom, app_tree("hello"), host);
  ASSERT_TRUE(app.has_value());
  EXPECT_TRUE(app->is_mounted());
  EXPECT_EQ(dom.describe(host), "<main><div>'hello'</div></main>");
}

TEST(MountedApp, UpdateReconcilesTheMountedApp) {
  FakeDom dom;
  const DomNodeId host = *dom.create_element("main", std::nullopt);
  auto app = MountedApp::mount(dom, app_tree("one"), host);
  ASSERT_TRUE(app.has_value());
  const DomNodeId app_root = dom.find_node(host)->child_ids.front();

  ASSERT_TRUE(app->update(app_tree("two")).has_value());
  EXPECT_EQ(dom.describe(host), "<main><div>'two'</div></main>");
  EXPECT_EQ(dom.find_node(host)->child_ids.front(), app_root);
}

TEST(MountedApp, SiblingComponentCountersKeepStateAcrossPropUpdates) {
  FakeDom dom;
  const DomNodeId host = *dom.create_element("main", std::nullopt);
  auto app = MountedApp::mount(dom, mounted_counters("first", "second", 0, 10), host);
  ASSERT_TRUE(app.has_value());
  EXPECT_EQ(dom.describe(host),
            "<main><div><div><button>'first'</button>'0'</div>"
            "<div><button>'second'</button>'10'</div></div></main>");

  const DomNodeId container = dom.find_node(host)->child_ids.front();
  const DomNodeId first_counter = dom.find_node(container)->child_ids.front();
  const DomNodeId first_button = dom.find_node(first_counter)->child_ids.front();
  dom.fire_browser_event(first_button, "click");
  EXPECT_EQ(dom.describe(host),
            "<main><div><div><button>'first'</button>'1'</div>"
            "<div><button>'second'</button>'10'</div></div></main>");

  ASSERT_TRUE(app->update(mounted_counters("renamed", "other", 99, 88)).has_value());
  EXPECT_EQ(dom.describe(host),
            "<main><div><div><button>'renamed'</button>'1'</div>"
            "<div><button>'other'</button>'10'</div></div></main>");

  const DomNodeId second_counter = dom.find_node(container)->child_ids.back();
  const DomNodeId second_button = dom.find_node(second_counter)->child_ids.front();
  dom.fire_browser_event(second_button, "click");
  EXPECT_EQ(dom.describe(host),
            "<main><div><div><button>'renamed'</button>'1'</div>"
            "<div><button>'other'</button>'11'</div></div></main>");
  EXPECT_TRUE(dom.rejected_calls().empty());
}

TEST(MountedApp, DestroyRemovesTheAppFromItsHost) {
  FakeDom dom;
  const DomNodeId host = host_with_loading_markup(dom);
  auto app = MountedApp::mount(dom, app_tree("bye"), host);
  ASSERT_TRUE(app.has_value());

  ASSERT_TRUE(app->unmount().has_value());
  EXPECT_FALSE(app->is_mounted());
  EXPECT_EQ(dom.describe(host), "<main></main>");
}

TEST(MountedApp, DestroyAndUpdateAfterDestroyReportErrors) {
  FakeDom dom;
  const DomNodeId host = *dom.create_element("main", std::nullopt);
  auto app = MountedApp::mount(dom, app_tree("x"), host);
  ASSERT_TRUE(app.has_value());
  ASSERT_TRUE(app->unmount().has_value());

  EXPECT_FALSE(app->unmount().has_value());
  EXPECT_FALSE(app->update(app_tree("y")).has_value());
}

TEST(MountedApp, LifecycleMisuseIsReportedAsWhatItIs) {
  FakeDom dom;
  const DomNodeId host = *dom.create_element("main", std::nullopt);
  Reconciler reconciler{dom};
  EXPECT_EQ(reconciler.update(app_tree("x")).error().kind(), DomErrorKind::NotMounted);
  EXPECT_EQ(reconciler.remove().error().kind(), DomErrorKind::NotMounted);
  ASSERT_TRUE(reconciler.mount(app_tree("x"), host).has_value());
  EXPECT_EQ(reconciler.mount(app_tree("x"), host).error().kind(), DomErrorKind::AlreadyMounted);
}

TEST(MountedApp, DestroyingAReplacedAppLeavesTheNewOneInPlace) {
  FakeDom dom;
  const DomNodeId host = *dom.create_element("main", std::nullopt);
  auto replaced = MountedApp::mount(dom, Node{FragmentNode{}}, host);
  ASSERT_TRUE(replaced.has_value());
  auto replacement = MountedApp::mount(dom, app_tree("new"), host);
  ASSERT_TRUE(replacement.has_value());
  const std::string shown = dom.describe(host);

  ASSERT_TRUE(replaced->unmount().has_value());

  EXPECT_EQ(dom.describe(host), shown);
}

TEST(MountedApp, AReplacedAppLeavesNoPortalContentBehind) {
  FakeDom dom;
  const DomNodeId host = *dom.create_element("main", std::nullopt);
  const DomNodeId aside = *dom.create_element("aside", std::nullopt);
  auto replaced = MountedApp::mount(
      dom, Node{FragmentNode{.children = {app_tree("old"), portal(text_node("away"), aside)}}}, host);
  ASSERT_TRUE(replaced.has_value());
  auto replacement = MountedApp::mount(dom, app_tree("new"), host);
  ASSERT_TRUE(replacement.has_value());

  (void)replaced->unmount();

  EXPECT_EQ(dom.describe(aside), "<aside></aside>");
}

TEST(MountedApp, DroppingTheHandleRemovesTheApp) {
  FakeDom dom;
  const DomNodeId host = *dom.create_element("main", std::nullopt);
  {
    auto app = MountedApp::mount(dom, app_tree("scoped"), host);
    ASSERT_TRUE(app.has_value());
    EXPECT_EQ(dom.describe(host), "<main><div>'scoped'</div></main>");
  }
  EXPECT_EQ(dom.describe(host), "<main></main>");
}

TEST(MountedApp, MovedHandleKeepsTheAppMounted) {
  FakeDom dom;
  const DomNodeId host = *dom.create_element("main", std::nullopt);
  auto app = MountedApp::mount(dom, app_tree("moved"), host);
  ASSERT_TRUE(app.has_value());
  {
    MountedApp taken = std::move(*app);
    EXPECT_TRUE(taken.is_mounted());
    EXPECT_FALSE(app->is_mounted());
    EXPECT_EQ(dom.describe(host), "<main><div>'moved'</div></main>");
  }
  EXPECT_EQ(dom.describe(host), "<main></main>");
}

TEST(MountedApp, MoveAssignmentDestroysTheReplacedApp) {
  FakeDom dom;
  const DomNodeId first_host = *dom.create_element("main", std::nullopt);
  const DomNodeId second_host = *dom.create_element("main", std::nullopt);
  auto first = MountedApp::mount(dom, app_tree("first"), first_host);
  auto second = MountedApp::mount(dom, app_tree("second"), second_host);
  ASSERT_TRUE(first.has_value() && second.has_value());

  *first = std::move(*second);
  EXPECT_EQ(dom.describe(first_host), "<main></main>");
  EXPECT_EQ(dom.describe(second_host), "<main><div>'second'</div></main>");
}

TEST(MountedApp, AFailedHydrationReportsTheErrorAndEmptiesTheHost) {
  FakeDom dom;
  const DomNodeId host = host_with_loading_markup(dom);

  const auto app = MountedApp::hydrate(dom, app_tree("ready"), host);

  ASSERT_FALSE(app.has_value());
  EXPECT_EQ(app.error().kind(), DomErrorKind::HydrationMismatch);
  EXPECT_EQ(dom.describe(host), "<main></main>");
  EXPECT_TRUE(dom.rejected_calls().empty());
}

TEST(MountedApp, AHandlerMayDestroyItsOwnApp) {
  FakeDom dom;
  const DomNodeId host = *dom.create_element("main", std::nullopt);
  std::optional<MountedApp> app;
  std::string said;
  Node tree = element("button")
                  .event("click", [&app, &said, farewell = std::string(40, 'x')] {
                    ASSERT_TRUE(app->unmount().has_value());
                    said = farewell;
                  })
                  .build();
  auto mounted = MountedApp::mount(dom, std::move(tree), host);
  ASSERT_TRUE(mounted.has_value());
  app.emplace(std::move(*mounted));

  dom.fire_browser_event(dom.find_node(host)->child_ids.front(), "click");

  EXPECT_EQ(dom.describe(host), "<main></main>");
  EXPECT_EQ(said, std::string(40, 'x'));
}

TEST(MountedApp, AnEffectMayDestroyItsOwnAppAfterARerender) {
  FakeDom dom;
  const DomNodeId host = *dom.create_element("main", std::nullopt);
  std::optional<MountedApp> app;
  std::string said;
  Node tree = component_of([&app, &said] {
    const auto clicks = use_state<int>(0);
    use_effect([&app, &said, count = clicks.get()] -> EffectBody {
      return EffectBody{.run = [&app, &said, count, farewell = std::string(40, 'x')] {
        if (count > 0) {
          ASSERT_TRUE(app->unmount().has_value());
          said = farewell;
        }
      }};
    }, DependencyList(clicks.get()));
    return element("button").event("click", [clicks] { clicks.set(clicks.get() + 1); }).build();
  });
  auto mounted = MountedApp::mount(dom, std::move(tree), host);
  ASSERT_TRUE(mounted.has_value());
  app.emplace(std::move(*mounted));

  dom.fire_browser_event(dom.find_node(host)->child_ids.front(), "click");

  EXPECT_EQ(dom.describe(host), "<main></main>");
  EXPECT_EQ(said, std::string(40, 'x'));
}

TEST(MountedApp, EffectsAfterTheOneThatDestroyedTheAppDoNotRun) {
  FakeDom dom;
  const DomNodeId host = *dom.create_element("main", std::nullopt);
  std::optional<MountedApp> app;
  std::vector<int> later_runs;
  Node tree = component_of([&app, &later_runs] {
    const auto clicks = use_state<int>(0);
    use_effect([&app, count = clicks.get()] -> EffectBody {
      return EffectBody{.run = [&app, count] {
        if (count > 0) {
          ASSERT_TRUE(app->unmount().has_value());
        }
      }};
    });
    use_effect([&later_runs, count = clicks.get()] -> EffectBody {
      return EffectBody{.run = [&later_runs, count] { later_runs.push_back(count); }};
    });
    return element("button").event("click", [clicks] { clicks.set(clicks.get() + 1); }).build();
  });
  auto mounted = MountedApp::mount(dom, std::move(tree), host);
  ASSERT_TRUE(mounted.has_value());
  app.emplace(std::move(*mounted));

  dom.fire_browser_event(dom.find_node(host)->child_ids.front(), "click");

  EXPECT_EQ(dom.describe(host), "<main></main>");
  EXPECT_EQ(later_runs, std::vector<int>{0});
}

namespace {

// Calls on_version from an effect each time the version prop changes.
template <typename Reaction>
Node versioned(int version, Reaction on_version) {
  return component_of([version, on_version] {
    use_effect([version, on_version] -> EffectBody {
      return EffectBody{.run = [version, on_version] { on_version(version); }};
    }, DependencyList(version));
    return element("p").child(text_node(std::to_string(version))).build();
  });
}

}  // namespace

TEST(MountedApp, AnEffectMayDestroyItsOwnAppDuringAnUpdate) {
  FakeDom dom;
  const DomNodeId host = *dom.create_element("main", std::nullopt);
  std::optional<MountedApp> app;
  const auto leave_at_two = [&app](int version) {
    if (version == 2) {
      ASSERT_TRUE(app->unmount().has_value());
    }
  };
  auto mounted = MountedApp::mount(dom, versioned(1, leave_at_two), host);
  ASSERT_TRUE(mounted.has_value());
  app.emplace(std::move(*mounted));

  ASSERT_TRUE(app->update(versioned(2, leave_at_two)).has_value());

  EXPECT_FALSE(app->is_mounted());
  EXPECT_EQ(dom.describe(host), "<main></main>");
}

TEST(MountedApp, AnEffectMayUpdateItsOwnAppDuringAnUpdate) {
  FakeDom dom;
  const DomNodeId host = *dom.create_element("main", std::nullopt);
  std::optional<MountedApp> app;
  std::function<void(int)> move_on;
  move_on = [&app, &move_on](int version) {
    if (version == 2) {
      ASSERT_TRUE(app->update(versioned(3, move_on)).has_value());
    }
  };
  auto mounted = MountedApp::mount(dom, versioned(1, move_on), host);
  ASSERT_TRUE(mounted.has_value());
  app.emplace(std::move(*mounted));

  ASSERT_TRUE(app->update(versioned(2, move_on)).has_value());

  EXPECT_EQ(dom.describe(host), "<main><p>'3'</p></main>");
}

// Dropping an app during unwinding must not start queued work: what
// it threw would have nowhere to go.
TEST(MountedApp, AnAppDroppedWhileAnExceptionUnwindsStartsNoQueuedWork) {
  FakeDom dom;
  const DomNodeId staying_host = *dom.create_element("main", std::nullopt);
  const DomNodeId leaving_host = *dom.create_element("aside", std::nullopt);
  std::optional<State<int>> staying_state;
  auto staying = MountedApp::mount(dom, component_of([&staying_state] {
    const auto shown = use_state<int>(0);
    staying_state = shown;
    if (shown.get() == 1) {
      throw std::runtime_error{"cannot show one"};
    }
    return element("p").build();
  }), staying_host);
  ASSERT_TRUE(staying.has_value());

  EXPECT_THROW(
      {
        auto leaving = MountedApp::mount(dom, component_of([&staying_state] {
          use_effect([&staying_state] -> EffectBody {
            return EffectBody{.cleanup = [&staying_state] { staying_state->set(1); }};
          }, no_dependencies());
          return element("i").build();
        }), leaving_host);
        ASSERT_TRUE(leaving.has_value());
        throw std::logic_error{"first"};
      },
      std::logic_error);
}

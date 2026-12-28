#include <gtest/gtest.h>
#include <utility>
#include <stdexcept>
#include <functional>

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "fake_dom.hpp"
#include "graft/builder.hpp"
#include "graft/reconciler.hpp"
#include "graft/component.hpp"
#include "graft/hooks.hpp"
#include "graft/suspense.hpp"
#include "graft/failure_reporter.hpp"
#include "graft/render.hpp"
#include "graft/scheduler.hpp"
#include "graft/server_renderer.hpp"
#include "graft/state.hpp"
#include "queued_flush_strategy.hpp"
#include "server_page.hpp"

using namespace graft;
using graft::test::FakeDom;
using graft::test::QueuedFlushStrategy;
using graft::test::ServerPage;

namespace {

// Counts how many times the component body ran.
struct RenderCounter {
  int render_count{0};
};

Node counter_component(RenderCounter& counter) {
  ++counter.render_count;
  return Node{ElementNode{.tag_name = "div", .children = {TextNode{"counter"}}}};
}

Node stateful_component(State<int> count_handle) {
  return Node{ElementNode{
      .tag_name = "div",
      .children = {TextNode{std::to_string(count_handle.get())}},
  }};
}

// Shows a count that its mount effect raises from 0 to 1.
Node raises_on_mount() {
  return component_of([] {
    const auto count = use_state<int>(0);
    use_effect([count] -> EffectBody {
      return EffectBody{.run = [count] {
        if (count.get() == 0) {
          count.set(1);
        }
      }};
    });
    return element("p").child(text_node(std::to_string(count.get()))).build();
  });
}

// A parent showing a status that its child's cleanup changes.
Node parent_with_leaving_child(bool child_present) {
  return component_of([child_present] {
    const auto status = use_state<std::string>("here");
    auto box = element("div").child(text_node(status.get()));
    if (child_present) {
      std::move(box).child(component_of([status] {
        use_effect([status] -> EffectBody {
          return EffectBody{.cleanup = [status] { status.set("gone"); }};
        }, no_dependencies());
        return element("i").build();
      }));
    }
    return std::move(box).build();
  });
}

struct TagHelperProps {
  int value{0};
};

Node tag_helper_view(TagHelperProps props) {
  return element("p").child(text_node(std::to_string(props.value))).build();
}

Node tag_helper_other(TagHelperProps /*unused_props*/) {
  return element("p").child(text_node("other")).build();
}

struct LabeledCounterProps {
  int start{0};
  std::string label;
};

Node labeled_counter_view(LabeledCounterProps props) {
  const State<int> count = use_state<int>(props.start);
  return element("button")
      .event("click", [count] { count.set(count.get() + 1); })
      .child(text_node(props.label + ":" + std::to_string(count.get())))
      .build();
}

struct CounterProps {
  int start{0};
};

Node counter_view(CounterProps props) {
  const State<int> count = use_state<int>(props.start);
  return element("div")
      .child(element("button")
                 .event("click", [count] { count.set(count.get() + 1); })
                 .child(text_node("+"))
                 .build())
      .child(text_node(std::to_string(count.get())))
      .build();
}

struct IsolationProps {
  bool show_child{false};
  std::string label;
};

Node isolation_parent(IsolationProps props) {
  Node child = Node{FragmentNode{}};
  if (props.show_child) {
    child = component<CounterProps>(&counter_view, CounterProps{.start = 5});
  }
  const State<std::string> label = use_state<std::string>(props.label);
  return element("div")
      .child(std::move(child))
      .child(element("p").child(text_node(label.get())).build())
      .build();
}

Node first_view(TagHelperProps /*unused_props*/) {
  return element("p").child(text_node(std::to_string(use_state<int>(1).get()))).build();
}

Node second_view(TagHelperProps /*unused_props*/) {
  return element("p").child(text_node(std::to_string(use_state<int>(2).get()))).build();
}

Node legacy_component_view(TagHelperProps props) {
  return component_of([props] {
    const State<int> count = use_state<int>(props.value);
    return element("p").child(text_node("legacy:" + std::to_string(count.get()))).build();
  });
}

}  // namespace

TEST(Runtime, StateSetByAnEffectDuringMountRendersAfterTheMount) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);

  auto root = RenderRoot::create(fake_dom, raises_on_mount(), host);

  ASSERT_TRUE(root.has_value());
  EXPECT_EQ(fake_dom.describe(host), "<main><p>'1'</p></main>");
}

TEST(Runtime, StateSetByAnEffectDuringHydrationRendersAfterTheHydration) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  const DomNodeId paragraph = *fake_dom.create_element("p", std::nullopt);
  ASSERT_TRUE(fake_dom.append_child(paragraph, *fake_dom.create_text("0")).has_value());
  ASSERT_TRUE(fake_dom.append_child(host, paragraph).has_value());

  auto root = RenderRoot::hydrate(fake_dom, raises_on_mount(), host);

  ASSERT_TRUE(root.has_value());
  EXPECT_EQ(fake_dom.describe(host), "<main><p>'1'</p></main>");
}

TEST(Runtime, StateSetByAnEffectDuringAnUpdateRendersAfterTheUpdate) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  auto follows = [](int version) {
    return component_of([version] {
      const auto seen = use_state<int>(0);
      use_effect([seen, version] -> EffectBody {
        return EffectBody{.run = [seen, version] { seen.set(version); }};
      }, DependencyList(version));
      return element("p").child(text_node(std::to_string(seen.get()))).build();
    });
  };
  auto root = RenderRoot::create(fake_dom, follows(1), host);
  ASSERT_TRUE(root.has_value());

  ASSERT_TRUE(root->update(follows(2)).has_value());

  EXPECT_EQ(fake_dom.describe(host), "<main><p>'2'</p></main>");
}

TEST(Runtime, StateSetByACleanupDuringAnUpdateRendersAfterTheUpdate) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  auto root = RenderRoot::create(fake_dom, parent_with_leaving_child(true), host);
  ASSERT_TRUE(root.has_value());

  ASSERT_TRUE(root->update(parent_with_leaving_child(false)).has_value());

  EXPECT_EQ(fake_dom.describe(host), "<main><div>'gone'</div></main>");
  EXPECT_TRUE(fake_dom.rejected_calls().empty());
}

TEST(Runtime, StateSetByACleanupWhileTheRootIsDestroyedIsHarmless) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  {
    auto root = RenderRoot::create(fake_dom, parent_with_leaving_child(true), host);
    ASSERT_TRUE(root.has_value());
  }
  EXPECT_TRUE(fake_dom.rejected_calls().empty());
}

namespace {

// Two siblings: the first one's cleanup sets state the second owns.
Node cleanup_reaching_its_sibling(int& sibling_render_count) {
  const auto shared_status = std::make_shared<std::optional<State<int>>>();
  Node leaves = component_of([shared_status] {
    use_effect([shared_status] -> EffectBody {
      return EffectBody{.cleanup = [shared_status] { (*shared_status)->set(1); }};
    }, no_dependencies());
    return element("i").build();
  });
  Node owns_status = component_of([shared_status, &sibling_render_count] {
    ++sibling_render_count;
    *shared_status = use_state<int>(0);
    return element("b").build();
  });
  return Node{FragmentNode{.children = {std::move(leaves), std::move(owns_status)}}};
}

}  // namespace

TEST(Runtime, NothingRendersWhileTheRootIsBeingDestroyed) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  int render_count = 0;
  {
    auto root = RenderRoot::create(fake_dom, cleanup_reaching_its_sibling(render_count), host);
    ASSERT_TRUE(root.has_value());
  }

  EXPECT_EQ(render_count, 1);
}

TEST(Runtime, NothingRendersWhileTheRootIsBeingRemoved) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  int render_count = 0;
  auto root = RenderRoot::create(fake_dom, cleanup_reaching_its_sibling(render_count), host);
  ASSERT_TRUE(root.has_value());

  ASSERT_TRUE(root->remove().has_value());

  EXPECT_EQ(render_count, 1);
  EXPECT_EQ(fake_dom.describe(host), "<main></main>");
}

TEST(Runtime, AnEffectRunsOnceItsElementIsInThePage) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  std::string seen_by_effect;
  Node tree = component_of([&fake_dom, &seen_by_effect, host] {
    const auto input = use_ref<ElementRef>([] { return ElementRef{}; });
    use_effect([input, &fake_dom, &seen_by_effect, host] -> EffectBody {
      return EffectBody{.run = [input, &fake_dom, &seen_by_effect, host] {
        seen_by_effect = input->get().has_value() ? fake_dom.describe(host) : "no node";
      }};
    });
    return element("input").element_ref(*input).build();
  });

  auto root = RenderRoot::create(fake_dom, std::move(tree), host);

  ASSERT_TRUE(root.has_value());
  EXPECT_EQ(seen_by_effect, fake_dom.describe(host));
}

TEST(Runtime, RendersThatLandBeforeAFlushRunAnEffectOnce) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  QueuedFlushStrategy queued;
  std::vector<int> runs;
  auto versioned = [&runs](int version) {
    return component_of([&runs, version] {
      use_effect([&runs, version] -> EffectBody {
        return EffectBody{.run = [&runs, version] { runs.push_back(version); }};
      });
      return element("p").build();
    });
  };
  auto root = RenderRoot::create(fake_dom, versioned(1), host);
  ASSERT_TRUE(root.has_value());
  ASSERT_TRUE(root->update(versioned(2)).has_value());

  queued.run_pending();

  EXPECT_EQ(runs, std::vector<int>{2});
}

namespace {

// A component that cannot render here: it suspends with no boundary
// above it, which fails whatever pass it is part of.
Node cannot_render() {
  return component_of([] {
    const PendingWork finished;
    finished.complete();
    return suspend(finished);
  });
}

Node number_paragraph(int number) { return element("p").child(text_node(std::to_string(number))).build(); }

Node starts_at_one() { return number_paragraph(use_state<int>(1).get()); }
Node starts_at_two() { return number_paragraph(use_state<int>(2).get()); }

// Mounts first under a div, updates the same position to second, and
// returns what the host shows.
std::string swapped(const Node& first, const Node& second) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  auto root = RenderRoot::create(fake_dom, element("div").child(first).build(), host);
  EXPECT_TRUE(root.has_value());
  EXPECT_TRUE(root->update(element("div").child(second).build()).has_value());
  return fake_dom.describe(host);
}

}  // namespace

TEST(Runtime, ADifferentComponentAtTheSamePositionStartsWithItsOwnState) {
  const Node first = component_of([] { return number_paragraph(use_state<int>(1).get()); });
  const Node second = component_of([] { return number_paragraph(use_state<int>(2).get()); });

  EXPECT_EQ(swapped(first, second), "<main><div><p>'2'</p></div></main>");
}

TEST(Runtime, TwoPlainFunctionsOfOneTypeAreDifferentComponents) {
  EXPECT_EQ(swapped(component_of(&starts_at_one), component_of(&starts_at_two)),
            "<main><div><p>'2'</p></div></main>");
}

TEST(Runtime, TwoLambdasHeldAsStdFunctionAreDifferentComponents) {
  const std::function<Node()> first = [] { return number_paragraph(use_state<int>(1).get()); };
  const std::function<Node()> second = [] { return number_paragraph(use_state<int>(2).get()); };

  EXPECT_EQ(swapped(component_of(first), component_of(second)),
            "<main><div><p>'2'</p></div></main>");
}

TEST(Runtime, APortalsContentKeepsItsStateWhenItsParentUpdates) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  const DomNodeId aside = *fake_dom.create_element("aside", std::nullopt);
  int effect_runs = 0;
  const Node counter = component_of([&effect_runs] {
    const auto count = use_state<int>(0);
    use_effect([&effect_runs] -> EffectBody {
      return EffectBody{.run = [&effect_runs] { ++effect_runs; }};
    }, no_dependencies());
    return element("button")
        .event("click", [count] { count.set(count.get() + 1); })
        .child(text_node(std::to_string(count.get())))
        .build();
  });
  const auto tree = [&counter, aside](std::string title) {
    return element("div").child(text_node(title)).child(portal(counter, aside)).build();
  };
  auto root = RenderRoot::create(fake_dom, tree("first"), host);
  ASSERT_TRUE(root.has_value());
  fake_dom.fire_browser_event(fake_dom.find_node(aside)->child_ids.front(), "click");

  ASSERT_TRUE(root->update(tree("second")).has_value());

  EXPECT_EQ(fake_dom.describe(aside), "<aside><button>'1'</button></aside>");
  EXPECT_EQ(effect_runs, 1);
}

TEST(Runtime, AnUpdateThatFailsPartWayCanBeFollowedByAnother) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  const auto boundary = [](Node child) {
    return element("div").child(suspense(element("i").build(), {std::move(child)})).build();
  };
  auto root = RenderRoot::create(fake_dom, element("div").child(element("p").build()).build(), host);
  ASSERT_TRUE(root.has_value());

  ASSERT_FALSE(root->update(boundary(cannot_render())).has_value());
  ASSERT_TRUE(root->update(boundary(element("span").child(text_node("ok")).build())).has_value());

  EXPECT_EQ(fake_dom.describe(host), "<main><div><span>'ok'</span></div></main>");
}

TEST(Runtime, AFailedKeyedUpdateLeavesNoUntrackedNodes) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  const auto row = [](std::string key) { return element("li").key(key).child(text_node(key)).build(); };
  auto root = RenderRoot::create(fake_dom, element("ul").child(row("a")).build(), host);
  ASSERT_TRUE(root.has_value());

  ASSERT_FALSE(root->update(element("ul")
                                .child(row("a"))
                                .child(row("b"))
                                .child(element("li").key("c").child(cannot_render()).build())
                                .build())
                   .has_value());
  ASSERT_TRUE(root->update(element("ul").child(row("a")).build()).has_value());

  EXPECT_EQ(fake_dom.describe(host), "<main><ul><li>'a'</li></ul></main>");
}

TEST(Runtime, UpdatingBackToThePreviousTreeAfterAFailureRestoresIt) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  const auto before = [] {
    return element("div").attribute("class", "old").child(number_paragraph(1)).build();
  };
  auto root = RenderRoot::create(fake_dom, before(), host);
  ASSERT_TRUE(root.has_value());

  ASSERT_FALSE(root->update(element("div")
                                .attribute("class", "new")
                                .child(number_paragraph(2))
                                .child(cannot_render())
                                .build())
                   .has_value());
  ASSERT_TRUE(root->update(before()).has_value());

  EXPECT_EQ(fake_dom.describe(host), "<main><div><p>'1'</p></div></main>");
  const DomNodeId div = fake_dom.find_node(host)->child_ids.front();
  EXPECT_EQ(fake_dom.find_node(div)->attributes.at("class"), std::optional<std::string>{"old"});
}

TEST(Runtime, ARenderThatThrowsDoesNotStopLaterRenders) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  QueuedFlushStrategy queued;
  std::optional<State<int>> fragile_count;
  std::optional<State<int>> other_count;
  const Node fragile = component_of([&fragile_count] {
    fragile_count = use_state<int>(0);
    if (fragile_count->get() == 1) {
      throw std::runtime_error{"cannot show one"};
    }
    return number_paragraph(fragile_count->get());
  });
  const Node other = component_of([&other_count] {
    other_count = use_state<int>(0);
    return number_paragraph(other_count->get());
  });
  auto root = RenderRoot::create(fake_dom, element("div").child(fragile).child(other).build(), host);
  ASSERT_TRUE(root.has_value());

  fragile_count->set(1);
  other_count->set(5);
  EXPECT_THROW(queued.run_pending(), std::runtime_error);
  fragile_count->set(2);
  queued.run_pending();

  EXPECT_EQ(fake_dom.describe(host), "<main><div><p>'2'</p><p>'5'</p></div></main>");
}

TEST(Runtime, AnElementRefPassedAsATemporaryStillReceivesTheNode) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  const ElementRef input;

  auto root = RenderRoot::create(fake_dom, element("input").element_ref(ElementRef{input}).build(), host);

  ASSERT_TRUE(root.has_value());
  EXPECT_TRUE(input.get().has_value());
}

TEST(Runtime, ChangingOnlyTheElementRefMovesTheNodeToTheNewOne) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  const ElementRef first;
  const ElementRef second;
  auto root = RenderRoot::create(fake_dom, element("input").element_ref(first).build(), host);
  ASSERT_TRUE(root.has_value());

  ASSERT_TRUE(root->update(element("input").element_ref(second).build()).has_value());

  EXPECT_FALSE(first.get().has_value());
  EXPECT_TRUE(second.get().has_value());
}

TEST(Runtime, AReRenderThatFailsIsReportedToTheFailureCallback) {
  std::vector<std::string> reports;
  bool saw_fatal = false;
  set_failure_callback([&reports, &saw_fatal](const Failure& failure) {
    reports.push_back(failure.message);
    saw_fatal = saw_fatal || failure.is_fatal;
  });
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  std::optional<State<bool>> waiting;
  auto root = RenderRoot::create(fake_dom, component_of([&waiting] {
    waiting = use_state<bool>(false);
    if (waiting->get()) {
      return suspend(PendingWork{});
    }
    return element("p").build();
  }), host);
  ASSERT_TRUE(root.has_value());

  waiting->set(true);

  set_failure_callback([](const Failure&) {});
  ASSERT_EQ(reports.size(), 1);
  EXPECT_NE(reports.front().find("suspen"), std::string::npos) << reports.front();
  EXPECT_FALSE(saw_fatal);
}

TEST(Runtime, AnUnchangedValueIsPutBackOverWhatTheUserTyped) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  const auto tree = [] {
    return element("div")
        .child(element("input").attribute("value", "kept").build())
        .child(element("input").boolean_attribute("checked", true).build())
        .build();
  };
  auto root = RenderRoot::create(fake_dom, tree(), host);
  ASSERT_TRUE(root.has_value());
  const std::vector<DomNodeId> inputs =
      fake_dom.find_node(fake_dom.find_node(host)->child_ids.front())->child_ids;
  ASSERT_TRUE(fake_dom.set_attribute(inputs.at(0), "value", "typed").has_value());
  ASSERT_TRUE(fake_dom.set_boolean_attribute(inputs.at(1), "checked", false).has_value());

  ASSERT_TRUE(root->update(tree()).has_value());

  EXPECT_EQ(fake_dom.find_node(inputs.at(0))->attributes.at("value"),
            std::optional<std::string>{"kept"});
  EXPECT_TRUE(fake_dom.find_node(inputs.at(1))->attributes.contains("checked"));
}

TEST(Runtime, CleanupsRunInTheSameOrderWhetherTheRootIsRemovedOrDropped) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  std::vector<std::string> order;
  const auto logs_on_leave = [&order](std::string name) {
    use_effect([&order, name] -> EffectBody {
      return EffectBody{.cleanup = [&order, name] { order.push_back(name); }};
    }, no_dependencies());
  };
  const Node tree = component_of([logs_on_leave] {
    logs_on_leave("parent");
    return element("div")
        .child(component_of([logs_on_leave] {
          logs_on_leave("child");
          return element("i").build();
        }))
        .build();
  });
  {
    auto removed = RenderRoot::create(fake_dom, tree, host);
    ASSERT_TRUE(removed.has_value());
    ASSERT_TRUE(removed->remove().has_value());
  }
  const std::vector<std::string> removed_order = std::exchange(order, {});

  { ASSERT_TRUE(RenderRoot::create(fake_dom, tree, host).has_value()); }

  EXPECT_EQ(order, removed_order);
}

namespace {

// A helper that puts props on a render function: every component it
// makes is the same closure type.
Node with_props(Node (*render)(int), int number) {
  return component_of([render, number] { return render(number); });
}

Node shows_number_state(int number) { return number_paragraph(use_state<int>(number).get()); }

Node shows_text_state(int /*unused_number*/) {
  return element("p").child(text_node(use_state<std::string>("text").get())).build();
}

Node keyed(std::string key, Node component) {
  std::get<ComponentNode>(component).key = std::move(key);
  return component;
}

}  // namespace

TEST(Runtime, AHookSlotRefusesAValueOfAnotherType) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  auto root = RenderRoot::create(fake_dom, with_props(&shows_number_state, 1), host);
  ASSERT_TRUE(root.has_value());

  EXPECT_THROW((void)root->update(with_props(&shows_text_state, 1)), std::logic_error);
}

TEST(Runtime, AComponentGivenANewKeyStartsAgain) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  auto root =
      RenderRoot::create(fake_dom, keyed("first", with_props(&shows_number_state, 1)), host);
  ASSERT_TRUE(root.has_value());

  ASSERT_TRUE(root->update(keyed("second", with_props(&shows_number_state, 2))).has_value());

  EXPECT_EQ(fake_dom.describe(host), "<main><p>'2'</p></main>");
}

TEST(Runtime, ARenderThatThrowsDuringAnUpdateCanBeFollowedByAnother) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  const auto wrapped = [](Node child) { return element("div").child(std::move(child)).build(); };
  const Node throwing = component_of([]() -> Node { throw std::runtime_error{"cannot show"}; });
  auto root = RenderRoot::create(fake_dom, wrapped(element("p").build()), host);
  ASSERT_TRUE(root.has_value());

  EXPECT_THROW((void)root->update(wrapped(element("span").child(throwing).build())),
               std::runtime_error);
  ASSERT_TRUE(root->update(wrapped(element("span").child(text_node("ok")).build())).has_value());

  EXPECT_EQ(fake_dom.describe(host), "<main><div><span>'ok'</span></div></main>");
}

TEST(Runtime, AControlHeldUncheckedIsUncheckedAgain) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  const auto tree = [] { return element("input").boolean_attribute("checked", false).build(); };
  auto root = RenderRoot::create(fake_dom, tree(), host);
  ASSERT_TRUE(root.has_value());
  const DomNodeId input = fake_dom.find_node(host)->child_ids.front();
  ASSERT_TRUE(fake_dom.set_boolean_attribute(input, "checked", true).has_value());

  ASSERT_TRUE(root->update(tree()).has_value());

  EXPECT_FALSE(fake_dom.find_node(input)->attributes.contains("checked"));
}

// Another script moved a node the app is about to take out.
TEST(Runtime, ARemovalTheDomRefusesStillLeavesTheReconcilerUnmounted) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  const DomNodeId elsewhere = *fake_dom.create_element("aside", std::nullopt);
  const Node tree = component_of([] { return element("p").build(); });
  Reconciler reconciler{fake_dom};
  ASSERT_TRUE(reconciler.mount(tree, host).has_value());
  ASSERT_TRUE(
      fake_dom.append_child(elsewhere, fake_dom.find_node(host)->child_ids.front()).has_value());

  EXPECT_FALSE(reconciler.remove().has_value());

  const auto update = reconciler.update(tree);
  ASSERT_FALSE(update.has_value());
  EXPECT_EQ(update.error().kind(), DomErrorKind::NotMounted);
}

TEST(Runtime, AFallbackTheDomWillNotGiveUpDoesNotStopTheContentReturning) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  const DomNodeId elsewhere = *fake_dom.create_element("aside", std::nullopt);
  const PendingWork pending_work;
  const Node fallback = component_of([] { return element("i").build(); });
  const auto tree = [&pending_work, &fallback](bool waits) {
    return suspense(fallback, {component_of([pending_work, waits] {
                      return waits ? suspend(pending_work) : element("p").build();
                    })});
  };
  Reconciler reconciler{fake_dom};
  ASSERT_TRUE(reconciler.mount(tree(true), host).has_value());
  ASSERT_TRUE(
      fake_dom.append_child(elsewhere, fake_dom.find_node(host)->child_ids.front()).has_value());

  // Dropping the pending work by rendering without it takes the
  // fallback down; the dom refuses, and says so.
  EXPECT_FALSE(reconciler.update(tree(false)).has_value());

  EXPECT_EQ(fake_dom.describe(host), "<main><p></p></main>");
  ASSERT_TRUE(reconciler.update(tree(false)).has_value());
  EXPECT_EQ(fake_dom.describe(host), "<main><p></p></main>");
}

// A select can only show a value once the option for it exists, and
// the option may arrive with a child's own re-render.
TEST(Runtime, AValueIsAppliedAgainWhenAChildRendersOnItsOwn) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  std::optional<State<int>> options;
  const Node option_list = component_of([&options] {
    options = use_state<int>(0);
    return element("option").child(text_node(std::to_string(options->get()))).build();
  });
  auto root = RenderRoot::create(
      fake_dom, element("select").attribute("value", "b").child(option_list).build(), host);
  ASSERT_TRUE(root.has_value());
  const DomNodeId select = fake_dom.find_node(host)->child_ids.front();
  ASSERT_TRUE(fake_dom.set_attribute(select, "value", "a").has_value());

  options->set(1);

  EXPECT_EQ(fake_dom.find_node(select)->attributes.at("value"), std::optional<std::string>{"b"});
}

namespace {

// Two rows, with the ref on one of them.
Node rows_marking(const ElementRef& selected, std::size_t marked_row, std::size_t row_count = 2) {
  ElementBuilder list = element("ul");
  for (std::size_t row = 0; row < row_count; ++row) {
    ElementBuilder item = element("li");
    if (row == marked_row) {
      item.element_ref(selected);
    }
    list.child(item.build());
  }
  return list.build();
}

DomNodeId first_row(const FakeDom& fake_dom, DomNodeId host) {
  return fake_dom.find_node(fake_dom.find_node(host)->child_ids.front())->child_ids.front();
}

}  // namespace

TEST(Runtime, AnElementRefMovedToAnEarlierElementFollowsIt) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  const ElementRef selected;
  auto root = RenderRoot::create(fake_dom, rows_marking(selected, 1), host);
  ASSERT_TRUE(root.has_value());

  ASSERT_TRUE(root->update(rows_marking(selected, 0)).has_value());

  EXPECT_EQ(selected.get(), std::optional<DomNodeId>{first_row(fake_dom, host)});
}

TEST(Runtime, AnElementRefSurvivesTheRemovalOfTheElementThatHadIt) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  const ElementRef selected;
  auto root = RenderRoot::create(fake_dom, rows_marking(selected, 1), host);
  ASSERT_TRUE(root.has_value());

  ASSERT_TRUE(root->update(rows_marking(selected, 0, 1)).has_value());

  EXPECT_EQ(selected.get(), std::optional<DomNodeId>{first_row(fake_dom, host)});
}

// Deferred work must not turn an exception into a terminate: it goes
// to whoever started the work.
TEST(Runtime, AnEffectThatThrowsReachesWhoeverMounted) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  const Node tree = component_of([] {
    use_effect([] -> EffectBody {
      return EffectBody{.run = [] { throw std::runtime_error{"effect failed"}; }};
    });
    return element("p").build();
  });

  EXPECT_THROW((void)RenderRoot::create(fake_dom, tree, host), std::runtime_error);
}

TEST(Runtime, ARenderThatThrowsAfterAnEventReachesWhoeverRaisedIt) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  const Node tree = component_of([] {
    const auto clicks = use_state<int>(0);
    if (clicks.get() == 1) {
      throw std::runtime_error{"cannot show one"};
    }
    return element("button")
        .event("click", [clicks] { clicks.set(clicks.get() + 1); })
        .build();
  });
  auto root = RenderRoot::create(fake_dom, tree, host);
  ASSERT_TRUE(root.has_value());

  EXPECT_THROW(fake_dom.fire_browser_event(fake_dom.find_node(host)->child_ids.front(), "click"),
               std::runtime_error);
}

// The render the handler asked for must wait: throwing while its
// exception is on the way out would end the program.
TEST(Runtime, AHandlerThatSetsStateAndThrowsLeavesTheRenderForLater) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  const Node tree = component_of([] {
    const auto clicks = use_state<int>(0);
    return element("button")
        .event("click",
               [clicks] {
                 clicks.set(clicks.get() + 1);
                 if (clicks.get() == 1) {
                   throw std::runtime_error{"after setting"};
                 }
               })
        .child(text_node(std::to_string(clicks.get())))
        .build();
  });
  auto root = RenderRoot::create(fake_dom, tree, host);
  ASSERT_TRUE(root.has_value());
  const DomNodeId button = fake_dom.find_node(host)->child_ids.front();

  EXPECT_THROW(fake_dom.fire_browser_event(button, "click"), std::runtime_error);
  fake_dom.fire_browser_event(button, "click");

  EXPECT_EQ(fake_dom.describe(host), "<main><button>'2'</button></main>");
}

TEST(RenderRoot, MountsElementTreeUnderParent) {
  FakeDom fake_dom;
  const auto parent_result = fake_dom.create_element("main", std::nullopt);
  ASSERT_TRUE(parent_result.has_value());

  Node tree = ElementBuilder{"div"}
                   .attribute("class", "root")
                   .child(Node{TextNode{"hello"}})
                   .build();
  auto root_result = RenderRoot::create(fake_dom, std::move(tree), *parent_result);
  ASSERT_TRUE(root_result.has_value());

  const test::FakeDom::FakeNode* parent_node = fake_dom.find_node(*parent_result);
  ASSERT_EQ(parent_node->child_ids.size(), 1);
  const test::FakeDom::FakeNode* div_node = fake_dom.find_node(parent_node->child_ids.front());
  ASSERT_NE(div_node, nullptr);
  EXPECT_EQ(div_node->tag_name, "div");
  EXPECT_EQ(div_node->attributes.at("class"), std::optional<std::string>{"root"});
  ASSERT_EQ(div_node->child_ids.size(), 1);
  const test::FakeDom::FakeNode* text_node = fake_dom.find_node(div_node->child_ids.front());
  ASSERT_NE(text_node, nullptr);
  EXPECT_TRUE(text_node->is_text);
  EXPECT_EQ(text_node->text_content, "hello");
}

TEST(RenderRoot, UpdateChangesAttributeInPlace) {
  FakeDom fake_dom;
  const auto parent_result = fake_dom.create_element("main", std::nullopt);
  ASSERT_TRUE(parent_result.has_value());

  auto root_result = RenderRoot::create(fake_dom, ElementBuilder{"div"}.attribute("class", "a").build(),
                                        *parent_result);
  ASSERT_TRUE(root_result.has_value());
  auto update_result = root_result->update(ElementBuilder{"div"}.attribute("class", "b").build());
  ASSERT_TRUE(update_result.has_value());

  const test::FakeDom::FakeNode* parent_node = fake_dom.find_node(*parent_result);
  ASSERT_EQ(parent_node->child_ids.size(), 1);
  const test::FakeDom::FakeNode* div_node = fake_dom.find_node(parent_node->child_ids.front());
  EXPECT_EQ(div_node->attributes.at("class"), std::optional<std::string>{"b"});
}

TEST(RenderRoot, UpdateReplacesTagWhenKindChanges) {
  FakeDom fake_dom;
  const auto parent_result = fake_dom.create_element("main", std::nullopt);
  ASSERT_TRUE(parent_result.has_value());

  auto root_result = RenderRoot::create(fake_dom, ElementBuilder{"div"}.build(), *parent_result);
  ASSERT_TRUE(root_result.has_value());
  auto update_result = root_result->update(ElementBuilder{"span"}.build());
  ASSERT_TRUE(update_result.has_value());

  const test::FakeDom::FakeNode* parent_node = fake_dom.find_node(*parent_result);
  ASSERT_EQ(parent_node->child_ids.size(), 1);
  const test::FakeDom::FakeNode* span_node = fake_dom.find_node(parent_node->child_ids.front());
  EXPECT_EQ(span_node->tag_name, "span");
}

TEST(RenderRoot, UpdateTextContentReplacesText) {
  FakeDom fake_dom;
  const auto parent_result = fake_dom.create_element("main", std::nullopt);
  ASSERT_TRUE(parent_result.has_value());

  auto root_result = RenderRoot::create(fake_dom, text_node("first"), *parent_result);
  ASSERT_TRUE(root_result.has_value());
  auto update_result = root_result->update(text_node("second"));
  ASSERT_TRUE(update_result.has_value());

  const test::FakeDom::FakeNode* parent_node = fake_dom.find_node(*parent_result);
  ASSERT_EQ(parent_node->child_ids.size(), 1);
  const test::FakeDom::FakeNode* text_node = fake_dom.find_node(parent_node->child_ids.front());
  EXPECT_EQ(text_node->text_content, "second");
}

TEST(RenderRoot, RemoveDetachesContent) {
  FakeDom fake_dom;
  const auto parent_result = fake_dom.create_element("main", std::nullopt);
  ASSERT_TRUE(parent_result.has_value());

  auto root_result = RenderRoot::create(fake_dom, ElementBuilder{"div"}.build(), *parent_result);
  ASSERT_TRUE(root_result.has_value());
  ASSERT_TRUE(root_result->remove());

  const test::FakeDom::FakeNode* parent_node = fake_dom.find_node(*parent_result);
  EXPECT_TRUE(parent_node->child_ids.empty());
}

TEST(RenderRoot, EqualTreeSkipsDomWork) {
  FakeDom fake_dom;
  const auto parent_result = fake_dom.create_element("main", std::nullopt);
  ASSERT_TRUE(parent_result.has_value());

  auto root_result =
      RenderRoot::create(fake_dom, ElementBuilder{"div"}.attribute("class", "same").build(),
                         *parent_result);
  ASSERT_TRUE(root_result.has_value());
  const DomNodeId before = fake_dom.find_node(*parent_result)->child_ids.front();
  ASSERT_TRUE(root_result->update(ElementBuilder{"div"}.attribute("class", "same").build()));

  const test::FakeDom::FakeNode* parent_node = fake_dom.find_node(*parent_result);
  EXPECT_EQ(parent_node->child_ids.size(), 1);
  EXPECT_EQ(parent_node->child_ids.front(), before);
}

TEST(RenderRoot, KeyedReorderPreservesComponentState) {
  FakeDom fake_dom;
  const auto parent_result = fake_dom.create_element("main", std::nullopt);
  ASSERT_TRUE(parent_result.has_value());

  auto make_item = [](std::string key_text, std::string label) {
    return Node{ElementNode{
        .tag_name = "li",
        .children = {TextNode{std::move(label)}},
        .key = std::move(key_text),
    }};
  };

  auto root_result = RenderRoot::create(
      fake_dom,
      Node{FragmentNode{
          .children = {make_item("a", "alpha"), make_item("b", "beta"), make_item("c", "gamma")},
      }},
      *parent_result);
  ASSERT_TRUE(root_result.has_value());

  // Reverse the order: keyed reconciliation moves the existing
  // elements instead of rebuilding them.
  ASSERT_TRUE(root_result->update(
      Node{FragmentNode{
          .children = {make_item("c", "gamma"), make_item("b", "beta"), make_item("a", "alpha")},
      }}));

  const test::FakeDom::FakeNode* parent_node = fake_dom.find_node(*parent_result);
  ASSERT_EQ(parent_node->child_ids.size(), 3);
  const test::FakeDom::FakeNode* first_child = fake_dom.find_node(parent_node->child_ids.front());
  ASSERT_NE(first_child, nullptr);
  ASSERT_EQ(first_child->child_ids.size(), 1);
  const test::FakeDom::FakeNode* first_text = fake_dom.find_node(first_child->child_ids.front());
  EXPECT_EQ(first_text->text_content, "gamma");
}

TEST(RenderRoot, UnkeyedReorderRebuildsPositions) {
  FakeDom fake_dom;
  const auto parent_result = fake_dom.create_element("main", std::nullopt);
  ASSERT_TRUE(parent_result.has_value());

  auto root_result = RenderRoot::create(
      fake_dom,
      Node{FragmentNode{
          .children = {Node{TextNode{"one"}}, Node{TextNode{"two"}}},
      }},
      *parent_result);
  ASSERT_TRUE(root_result.has_value());
  const test::FakeDom::FakeNode* parent_node = fake_dom.find_node(*parent_result);
  const DomNodeId original_first = parent_node->child_ids.front();

  ASSERT_TRUE(root_result->update(Node{FragmentNode{
                                     .children = {Node{TextNode{"two"}}, Node{TextNode{"one"}}},
                                 }}));

  // Positional pairing: each slot's text is replaced in place, so
  // the first slot now reads "two" and the second "one". The dom
  // nodes are new (the Dom has no text setter), so state does not
  // survive a reorder.
  const test::FakeDom::FakeNode* updated_parent = fake_dom.find_node(*parent_result);
  ASSERT_EQ(updated_parent->child_ids.size(), 2);
  const test::FakeDom::FakeNode* first_text = fake_dom.find_node(updated_parent->child_ids.front());
  const test::FakeDom::FakeNode* second_text = fake_dom.find_node(updated_parent->child_ids.back());
  EXPECT_EQ(first_text->text_content, "two");
  EXPECT_EQ(second_text->text_content, "one");
  EXPECT_NE(original_first, updated_parent->child_ids.front());
}

TEST(Scheduler, BatchedRerendersFlushOnce) {
  FakeDom fake_dom;
  const auto parent_result = fake_dom.create_element("main", std::nullopt);
  ASSERT_TRUE(parent_result.has_value());

  struct Observed {
    State<int> count_handle;
    int mount_renders{0};
  } observed;
  auto make_component = [&observed] {
    return std::make_unique<ComponentInstance<std::function<Node()> >>(
        std::function<Node()>([&observed] {
          ++observed.mount_renders;
          if (!observed.count_handle.bound()) {
            observed.count_handle = use_state<int>(0);
          }
          return stateful_component(observed.count_handle);
        }));
  };
  auto root_result = RenderRoot::create(
      fake_dom,
      Node{ComponentNode{.construct_component = std::function<std::unique_ptr<ComponentBase>()>(make_component)}},
      *parent_result);
  ASSERT_TRUE(root_result.has_value());
  EXPECT_EQ(observed.mount_renders, 1);

  // Several sets in one handler: one flush, one re-render.
  QueuedFlushStrategy queued;
  observed.count_handle.set(1);
  observed.count_handle.set(2);
  observed.count_handle.set(3);
  EXPECT_EQ(observed.mount_renders, 1);
  queued.run_pending();
  EXPECT_EQ(observed.mount_renders, 2);

  const test::FakeDom::FakeNode* parent_node = fake_dom.find_node(*parent_result);
  ASSERT_FALSE(parent_node->child_ids.empty());
  const test::FakeDom::FakeNode* component_content = fake_dom.find_node(parent_node->child_ids.front());
  ASSERT_NE(component_content, nullptr);
  ASSERT_EQ(component_content->child_ids.size(), 1);
  const test::FakeDom::FakeNode* text_node = fake_dom.find_node(component_content->child_ids.front());
  EXPECT_EQ(text_node->text_content, "3");
}

TEST(Scheduler, StateSurvivesReRenderAndKeyedReorder) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  std::optional<State<int>> count_handle;
  const Node counter = component_of([&count_handle] {
    count_handle = use_state<int>(7);
    return stateful_component(*count_handle);
  });
  const auto row = [](std::string key, Node child) {
    return element("li").key(key).child(std::move(child)).build();
  };
  const auto list = [&](bool counter_first) {
    Node counting = row("counter", counter);
    Node other = row("other", element("p").build());
    ElementBuilder builder = element("ul");
    builder.child(counter_first ? counting : other).child(counter_first ? other : counting);
    return builder.build();
  };
  auto root = RenderRoot::create(fake_dom, list(true), host);
  ASSERT_TRUE(root.has_value());
  count_handle->set(9);

  ASSERT_TRUE(root->update(list(false)).has_value());

  EXPECT_EQ(fake_dom.describe(host), "<main><ul><li><p></p></li><li><div>'9'</div></li></ul></main>");
}

// An effect cleanup often resets state on the way out. The component
// is being removed at that point, so it must not render again.
TEST(Runtime, StateSetByACleanupDuringRemovalDoesNotRenderTheRemovedComponent) {
  FakeDom fake_dom;
  const auto parent_result = fake_dom.create_element("main", std::nullopt);
  ASSERT_TRUE(parent_result.has_value());
  int render_count = 0;

  auto with_child = [&render_count] {
    return element("div")
        .child(Node{ComponentNode{.construct_component = [&render_count] {
          auto body = [&render_count] {
            ++render_count;
            const auto status = use_state<int>(0);
            use_effect([status] -> EffectBody {
              return EffectBody{.cleanup = [status] { status.set(1); }};
            }, no_dependencies());
            return element("p").build();
          };
          return std::make_unique<ComponentInstance<decltype(body)>>(body);
        }}})
        .build();
  };

  auto root_result = RenderRoot::create(fake_dom, with_child(), *parent_result);
  ASSERT_TRUE(root_result.has_value());
  EXPECT_EQ(render_count, 1);

  ASSERT_TRUE(root_result->update(element("div").build()).has_value());

  EXPECT_EQ(render_count, 1);
  EXPECT_TRUE(fake_dom.rejected_calls().empty());
}

TEST(Runtime, ComponentTagHelperProducesComponentPosition) {
  const Node node = component<TagHelperProps>(&tag_helper_view, TagHelperProps{.value = 3});
  const auto* component_node = std::get_if<ComponentNode>(&node);
  ASSERT_NE(component_node, nullptr);
  EXPECT_FALSE(component_node->key.has_value());
  auto first_instance = component_node->construct_component();
  auto second_instance = component_node->construct_component();
  ASSERT_NE(first_instance, nullptr);
  ASSERT_NE(second_instance, nullptr);
  EXPECT_EQ(first_instance->identity(), second_instance->identity());
  EXPECT_EQ(render_to_string(node), "<p>3</p>");
}

TEST(Runtime, ComponentTagHelperIdentityUsesFunctionAddress) {
  const Node first_node = component<TagHelperProps>(&tag_helper_view, TagHelperProps{});
  const Node second_node = component<TagHelperProps>(&tag_helper_other, TagHelperProps{});
  const auto* first_component = std::get_if<ComponentNode>(&first_node);
  const auto* second_component = std::get_if<ComponentNode>(&second_node);
  ASSERT_NE(first_component, nullptr);
  ASSERT_NE(second_component, nullptr);
  auto first_instance = first_component->construct_component();
  auto first_again = first_component->construct_component();
  auto second_instance = second_component->construct_component();
  ASSERT_NE(first_instance, nullptr);
  ASSERT_NE(first_again, nullptr);
  ASSERT_NE(second_instance, nullptr);
  EXPECT_NE(first_instance->identity(), second_instance->identity());
  EXPECT_EQ(first_instance->identity(), first_again->identity());
  EXPECT_EQ(first_instance->identity().type,
            std::type_index(typeid(Node (*)(TagHelperProps))));
  EXPECT_EQ(first_instance->identity().function,
            reinterpret_cast<const void*>(&tag_helper_view));
}

TEST(Runtime, ComponentTagHelperKeyMatchesElementKeyRules) {
  const Node string_keyed = component<TagHelperProps>(&tag_helper_view, {}, std::string{"row"});
  const auto* string_component = std::get_if<ComponentNode>(&string_keyed);
  ASSERT_NE(string_component, nullptr);
  EXPECT_EQ(string_component->key, std::optional<std::string>{"row"});

  const Node integer_keyed = component<TagHelperProps>(&tag_helper_view, {}, 42);
  const auto* integer_component = std::get_if<ComponentNode>(&integer_keyed);
  ASSERT_NE(integer_component, nullptr);
  EXPECT_EQ(integer_component->key, std::optional<std::string>{"42"});

  const Node unkeyed = component<TagHelperProps>(&tag_helper_view, {});
  const auto* unkeyed_component = std::get_if<ComponentNode>(&unkeyed);
  ASSERT_NE(unkeyed_component, nullptr);
  EXPECT_FALSE(unkeyed_component->key.has_value());
}

TEST(Runtime, ComponentTagHelperKeepsStateAndSeesNewProps) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  auto root = RenderRoot::create(
      fake_dom,
      component<LabeledCounterProps>(&labeled_counter_view,
                                     LabeledCounterProps{.start = 5, .label = "a"}),
      host);
  ASSERT_TRUE(root.has_value());
  const DomNodeId button = fake_dom.find_node(host)->child_ids.front();
  fake_dom.fire_browser_event(button, "click");
  EXPECT_EQ(fake_dom.describe(host), "<main><button>'a:6'</button></main>");

  ASSERT_TRUE(root->update(component<LabeledCounterProps>(
                               &labeled_counter_view,
                               LabeledCounterProps{.start = 99, .label = "b"}))
                  .has_value());
  EXPECT_EQ(fake_dom.describe(host), "<main><button>'b:6'</button></main>");
}

TEST(Runtime, ComponentTagHelperSiblingsKeepSeparateState) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  auto root = RenderRoot::create(
      fake_dom,
      element("div")
          .child(component<CounterProps>(&counter_view, CounterProps{.start = 0}))
          .child(component<CounterProps>(&counter_view, CounterProps{.start = 10}))
          .build(),
      host);
  ASSERT_TRUE(root.has_value());
  const DomNodeId container = fake_dom.find_node(host)->child_ids.front();
  const DomNodeId first_counter = fake_dom.find_node(container)->child_ids.front();
  const DomNodeId first_button = fake_dom.find_node(first_counter)->child_ids.front();
  fake_dom.fire_browser_event(first_button, "click");

  EXPECT_EQ(fake_dom.describe(host),
            "<main><div><div><button>'+'</button>'1'</div>"
            "<div><button>'+'</button>'10'</div></div></main>");
}

TEST(Runtime, ComponentTagHelperDoesNotUseCallerHookSlots) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  auto root = RenderRoot::create(
      fake_dom,
      component<IsolationProps>(&isolation_parent,
                                IsolationProps{.show_child = true, .label = "parent"}),
      host);
  ASSERT_TRUE(root.has_value());
  EXPECT_EQ(fake_dom.describe(host),
            "<main><div><div><button>'+'</button>'5'</div><p>'parent'</p></div></main>");

  ASSERT_TRUE(root->update(component<IsolationProps>(
                               &isolation_parent,
                               IsolationProps{.show_child = false, .label = "parent"}))
                  .has_value());

  EXPECT_EQ(fake_dom.describe(host), "<main><div><p>'parent'</p></div></main>");
  EXPECT_TRUE(fake_dom.rejected_calls().empty());
}

TEST(Runtime, ComponentTagHelperDifferentFunctionStartsFresh) {
  EXPECT_EQ(swapped(component<TagHelperProps>(&first_view, TagHelperProps{}),
                    component<TagHelperProps>(&second_view, TagHelperProps{})),
            "<main><div><p>'2'</p></div></main>");
}

TEST(Runtime, ComponentTagHelperKeyedReorderKeepsState) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  const auto list = [](bool reversed) {
    Node first =
        component<CounterProps>(&counter_view, CounterProps{.start = 1}, std::string{"a"});
    Node second =
        component<CounterProps>(&counter_view, CounterProps{.start = 10}, std::string{"b"});
    ElementBuilder builder = element("ul");
    if (reversed) {
      builder.child(std::move(second)).child(std::move(first));
    } else {
      builder.child(std::move(first)).child(std::move(second));
    }
    return builder.build();
  };
  auto root = RenderRoot::create(fake_dom, list(false), host);
  ASSERT_TRUE(root.has_value());
  const DomNodeId list_node = fake_dom.find_node(host)->child_ids.front();
  const DomNodeId first_component = fake_dom.find_node(list_node)->child_ids.front();
  const DomNodeId first_button = fake_dom.find_node(first_component)->child_ids.front();
  fake_dom.fire_browser_event(first_button, "click");
  EXPECT_EQ(fake_dom.describe(host),
            "<main><ul><div><button>'+'</button>'2'</div>"
            "<div><button>'+'</button>'10'</div></ul></main>");

  ASSERT_TRUE(root->update(list(true)).has_value());

  EXPECT_EQ(fake_dom.describe(host),
            "<main><ul><div><button>'+'</button>'10'</div>"
            "<div><button>'+'</button>'2'</div></ul></main>");
}

TEST(Runtime, ComponentTagHelperKeyChangeStartsFresh) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  auto root = RenderRoot::create(
      fake_dom,
      component<CounterProps>(&counter_view, CounterProps{.start = 1}, std::string{"first"}),
      host);
  ASSERT_TRUE(root.has_value());
  const DomNodeId container = fake_dom.find_node(host)->child_ids.front();
  const DomNodeId button = fake_dom.find_node(container)->child_ids.front();
  fake_dom.fire_browser_event(button, "click");
  EXPECT_EQ(fake_dom.describe(host), "<main><div><button>'+'</button>'2'</div></main>");

  ASSERT_TRUE(root->update(component<CounterProps>(&counter_view, CounterProps{.start = 1},
                                                   std::string{"second"}))
                  .has_value());

  EXPECT_EQ(fake_dom.describe(host), "<main><div><button>'+'</button>'1'</div></main>");
}

TEST(Runtime, ComponentTagHelperHydratesAndUpdates) {
  const Node tree = component<LabeledCounterProps>(
      &labeled_counter_view, LabeledCounterProps{.start = 5, .label = "s"});
  const std::string server_markup = render_to_string(tree);
  EXPECT_NE(server_markup.find("<button"), std::string::npos);
  EXPECT_NE(server_markup.find("s:5"), std::string::npos);

  ServerPage page{tree};
  ASSERT_TRUE(page.reconciler.hydrate(tree, page.host).has_value());
  EXPECT_EQ(page.dom.node_count(), page.nodes_before);
  const DomNodeId adopted_button = page.child_at(0);
  page.dom.fire_browser_event(adopted_button, "click");
  EXPECT_NE(page.dom.describe(page.host).find("s:6"), std::string::npos);
}

TEST(Runtime, ComponentTagHelperWrapsExistingComponentOf) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  auto root = RenderRoot::create(
      fake_dom,
      component<TagHelperProps>(&legacy_component_view, TagHelperProps{.value = 4}),
      host);
  ASSERT_TRUE(root.has_value());
  EXPECT_EQ(fake_dom.describe(host), "<main><p>'legacy:4'</p></main>");

  ASSERT_TRUE(root->update(component<TagHelperProps>(&legacy_component_view,
                                                     TagHelperProps{.value = 7}))
                  .has_value());

  EXPECT_EQ(fake_dom.describe(host), "<main><p>'legacy:4'</p></main>");
  EXPECT_TRUE(fake_dom.rejected_calls().empty());
}

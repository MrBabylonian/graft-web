// Delegated event dispatch: reconciler-level tests proving the
// capture-phase contract without a browser. One listener per event
// type on the mount root, lookup by element ID and event type.
#include <gtest/gtest.h>
#include <vector>
#include <string>
#include <memory>

#include "fake_dom.hpp"
#include "graft/builder.hpp"
#include "graft/reconciler.hpp"
#include "graft/component.hpp"
#include "graft/event.hpp"
#include "graft/state.hpp"
#include "mounted.hpp"

using namespace graft;
using graft::test::FakeDom;
using graft::test::Mounted;

namespace {

// One mounted click target plus its handler bookkeeping.
struct ClickHarness {
  explicit ClickHarness(FakeDom& dom, Node tree) : reconciler(dom) {
    auto parent_result = dom.create_element("main", std::nullopt);
    EXPECT_TRUE(parent_result.has_value());
    mount_result = reconciler.mount(std::move(tree), *parent_result);
  }

  Reconciler reconciler;
  std::expected<DomNodeId, DomError> mount_result;
};

Node button_tree(int& click_count, int& input_count, std::optional<std::string>* last_value) {
  return Node{ElementNode{
      .tag_name = "div",
      .event_bindings = {
          EventBinding{
              .event_name = "click",
              .handler = make_handler([&click_count] { ++click_count; }),
          },
          EventBinding{
              .event_name = "input",
              .handler = make_handler(
                  [last_value](Event event) { *last_value = event.target_value(); }),
          },
      },
      .children = {
          Node{ElementNode{
              .tag_name = "button",
              .event_bindings = {
                  EventBinding{
                      .event_name = "click",
                      .handler = make_handler([&input_count] { ++input_count; }),
                  },
              },
              .children = {Node{TextNode{"go"}}},
          }},
      },
  }};
}

}  // namespace

TEST(EventDispatch, ListenerAttachesOncePerEventTypeOnRoot) {
  FakeDom fake_dom;
  int click_count{0};
  int input_count{0};
  std::optional<std::string> last_value;
  ClickHarness harness{fake_dom, button_tree(click_count, input_count, &last_value)};
  ASSERT_TRUE(harness.mount_result.has_value());

  // The div is the content root: it carries both listeners. The
  // button's click rides the same div-level listener; no extra
  // listener exists on the button.
  const auto* root_node = fake_dom.find_node(*harness.mount_result);
  ASSERT_NE(root_node, nullptr);
  EXPECT_EQ(root_node->listener_types, (std::vector<std::string>{"click", "input"}));

  const DomNodeId button_id = root_node->child_ids.front();
  const auto* button_node = fake_dom.find_node(button_id);
  ASSERT_NE(button_node, nullptr);
  EXPECT_TRUE(button_node->listener_types.empty());
}

TEST(EventDispatch, DispatchFromRootReachesDeepElementHandler) {
  FakeDom fake_dom;
  int click_count{0};
  int input_count{0};
  std::optional<std::string> last_value;
  ClickHarness harness{fake_dom, button_tree(click_count, input_count, &last_value)};
  ASSERT_TRUE(harness.mount_result.has_value());

  const DomNodeId root_id = *harness.mount_result;
  const auto* root_node = fake_dom.find_node(root_id);
  const DomNodeId button_id = root_node->child_ids.front();

  // A capture-phase click on the button bubbles up to the root
  // listener, which resolves the binding through the button.
  harness.reconciler.dispatch_event("click", button_id, Event{std::nullopt});
  EXPECT_EQ(input_count, 1);
  EXPECT_EQ(click_count, 0);

  // An input event on the root itself fires the root's input
  // binding with the event data.
  harness.reconciler.dispatch_event("input", root_id, Event{std::string{"typed"}});
  EXPECT_EQ(last_value, std::optional<std::string>{"typed"});
}

TEST(EventDispatch, UnknownEventTypeAndElementAreNoOps) {
  FakeDom fake_dom;
  int click_count{0};
  int input_count{0};
  std::optional<std::string> last_value;
  ClickHarness harness{fake_dom, button_tree(click_count, input_count, &last_value)};
  ASSERT_TRUE(harness.mount_result.has_value());

  harness.reconciler.dispatch_event("keydown", *harness.mount_result, Event{std::nullopt});
  EXPECT_EQ(click_count, 0);
  EXPECT_EQ(input_count, 0);

  // An element outside the mounted tree has no bindings.
  auto stranger = fake_dom.create_element("aside", std::nullopt);
  ASSERT_TRUE(stranger.has_value());
  harness.reconciler.dispatch_event("click", *stranger, Event{std::nullopt});
  EXPECT_EQ(click_count, 0);
}

TEST(EventDispatch, UpdateRebindsHandlerAndDetachesOldBinding) {
  FakeDom fake_dom;
  int click_count{0};
  int replacement_count{0};
  std::optional<std::string> last_value;

  auto tree = [&click_count, &replacement_count](bool use_replacement) {
    return Node{ElementNode{
        .tag_name = "button",
        .event_bindings = {
            EventBinding{
                .event_name = "click",
                .handler = use_replacement
                               ? EventHandler{std::function<void()>{[&replacement_count] {
                                     ++replacement_count;
                                 }}}
                               : EventHandler{std::function<void()>{[&click_count] {
                                     ++click_count;
                                 }}},
                .passive = false,
            },
        },
        .children = {Node{TextNode{"go"}}},
    }};
  };

  Reconciler reconciler{fake_dom};
  auto parent_result = fake_dom.create_element("main", std::nullopt);
  ASSERT_TRUE(parent_result.has_value());
  ASSERT_TRUE(reconciler.mount(tree(false), *parent_result).has_value());
  const DomNodeId button_id = fake_dom.find_node(*parent_result)->child_ids.front();

  reconciler.dispatch_event("click", button_id, Event{std::nullopt});
  EXPECT_EQ(click_count, 1);
  EXPECT_EQ(replacement_count, 0);

  // Handlers cannot be compared, so an element that has them is
  // patched even when nothing else about it changed.
  ASSERT_TRUE(reconciler.update(tree(true)).has_value());

  reconciler.dispatch_event("click", button_id, Event{std::nullopt});
  EXPECT_EQ(replacement_count, 1);
  EXPECT_EQ(click_count, 1);
}

TEST(EventDispatch, RemoveThenRemountRegistersListenersAgain) {
  FakeDom fake_dom;
  int click_count{0};
  std::optional<std::string> last_value;
  int unused_input{0};
  Reconciler reconciler{fake_dom};
  auto parent_result = fake_dom.create_element("main", std::nullopt);
  ASSERT_TRUE(parent_result.has_value());
  auto first_mount = reconciler.mount(button_tree(click_count, unused_input, &last_value), *parent_result);
  ASSERT_TRUE(first_mount.has_value());

  ASSERT_TRUE(reconciler.remove().has_value());
  // A fresh mount on the same reconciler must attach listeners again;
  // stale bookkeeping from the removed mount must not suppress it.
  auto second_mount = reconciler.mount(button_tree(click_count, unused_input, &last_value), *parent_result);
  ASSERT_TRUE(second_mount.has_value());

  const DomNodeId root_id = *second_mount;
  const DomNodeId button_id = fake_dom.find_node(root_id)->child_ids.front();
  reconciler.dispatch_event("click", button_id, Event{std::nullopt});
  EXPECT_EQ(unused_input, 1);
  EXPECT_EQ(click_count, 0);
}

TEST(EventDispatch, SameTagUpdateWithSwappedHandlerRebinds) {
  FakeDom fake_dom;
  int first_count{0};
  int second_count{0};

  auto tree = [](std::function<void()> handler) {
    return Node{ElementNode{
        .tag_name = "button",
        .event_bindings = {
            EventBinding{
                .event_name = "click",
                .handler = EventHandler{std::function<void()>{std::move(handler)}},
                .passive = false,
            },
        },
        .children = {Node{TextNode{"go"}}},
    }};
  };

  Reconciler reconciler{fake_dom};
  auto parent_result = fake_dom.create_element("main", std::nullopt);
  ASSERT_TRUE(parent_result.has_value());
  ASSERT_TRUE(reconciler.mount(tree([&first_count] { ++first_count; }), *parent_result).has_value());
  const DomNodeId button_id = fake_dom.find_node(*parent_result)->child_ids.front();

  // Same tag, same attributes, same binding count, different
  // handler: the equality check must not skip the rebinding.
  ASSERT_TRUE(reconciler.update(tree([&second_count] { ++second_count; })).has_value());

  reconciler.dispatch_event("click", button_id, Event{std::nullopt});
  EXPECT_EQ(second_count, 1);
  EXPECT_EQ(first_count, 0);
}

TEST(EventDispatch, DetachedElementNoLongerDispatches) {
  FakeDom fake_dom;
  int click_count{0};
  int input_count{0};
  std::optional<std::string> last_value;

  Reconciler reconciler{fake_dom};
  auto parent_result = fake_dom.create_element("main", std::nullopt);
  ASSERT_TRUE(parent_result.has_value());
  ASSERT_TRUE(reconciler.mount(button_tree(click_count, input_count, &last_value), *parent_result)
                  .has_value());
  const DomNodeId root_id = *parent_result;
  const DomNodeId button_id = fake_dom.find_node(root_id)->child_ids.front();

  ASSERT_TRUE(reconciler.remove().has_value());

  reconciler.dispatch_event("click", button_id, Event{std::nullopt});
  EXPECT_EQ(click_count, 0);
}
TEST(EventDispatch, BrowserClickReachesNestedElementWithOwnHandler) {
  FakeDom fake_dom;
  int button_click_count{0};

  Reconciler reconciler{fake_dom};
  auto parent_result = fake_dom.create_element("main", std::nullopt);
  ASSERT_TRUE(parent_result.has_value());
  Node tree = element("div")
                   .child(element("button")
                              .event("click", [&button_click_count] { ++button_click_count; })
                              .child(text_node("go"))
                              .build())
                   .build();
  ASSERT_TRUE(reconciler.mount(std::move(tree), *parent_result).has_value());

  const DomNodeId root_id = fake_dom.find_node(*parent_result)->child_ids.front();
  const DomNodeId button_id = fake_dom.find_node(root_id)->child_ids.front();
  fake_dom.fire_browser_event(button_id, "click");

  EXPECT_EQ(button_click_count, 1);
}

TEST(EventDispatch, AClickInAPortalHostedInsideTheAppFiresItsHandlerOnce) {
  FakeDom fake_dom;
  int root_click_count{0};
  int button_click_count{0};

  auto parent_result = fake_dom.create_element("main", std::nullopt);
  ASSERT_TRUE(parent_result.has_value());
  auto host_result = fake_dom.create_element("section", std::nullopt);
  ASSERT_TRUE(host_result.has_value());

  Reconciler reconciler{fake_dom};
  Node tree = element("div")
                  .event("click", [&root_click_count] { ++root_click_count; })
                  .child(portal(element("button")
                                    .event("click", [&button_click_count] { ++button_click_count; })
                                    .build(),
                                *host_result))
                  .build();
  ASSERT_TRUE(reconciler.mount(std::move(tree), *parent_result).has_value());
  // The portal's host sits inside the app's own element, so both
  // capture listeners see a click on the button.
  const DomNodeId root_id = fake_dom.find_node(*parent_result)->child_ids.front();
  ASSERT_TRUE(fake_dom.append_child(root_id, *host_result).has_value());

  const DomNodeId button_id = fake_dom.find_node(*host_result)->child_ids.front();
  fake_dom.fire_browser_event(button_id, "click");
  EXPECT_EQ(button_click_count, 1);
  EXPECT_EQ(root_click_count, 0);

  fake_dom.fire_browser_event(*host_result, "click");
  EXPECT_EQ(button_click_count, 1);
  EXPECT_EQ(root_click_count, 1);
}

// With the default strategy a state change renders at once, which
// replaces the very handler that made it.
TEST(EventDispatch, AHandlerMayUseItsCapturesAfterSettingState) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  std::vector<std::string> log;
  auto body = [&log] {
    const auto count = use_state<int>(0);
    const std::string label = "clicked while the count was " + std::to_string(count.get());
    return element("button")
        .event("click", [count, label, &log] {
          count.set(count.get() + 1);
          log.push_back(label);
        })
        .child(text_node(std::to_string(count.get())))
        .build();
  };
  Reconciler reconciler{fake_dom};
  ASSERT_TRUE(reconciler.mount(component_of(body), host).has_value());
  const DomNodeId button = fake_dom.find_node(host)->child_ids.front();

  fake_dom.fire_browser_event(button, "click");
  fake_dom.fire_browser_event(button, "click");

  EXPECT_EQ(fake_dom.describe(host), "<main><button>'2'</button></main>");
  EXPECT_EQ(log, (std::vector<std::string>{"clicked while the count was 0",
                                           "clicked while the count was 1"}));
}

TEST(EventDispatch, OneEventThatSetsTwoStatesRendersOnce) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  int render_count = 0;
  auto body = [&render_count] {
    ++render_count;
    const auto first = use_state<int>(0);
    const auto second = use_state<int>(0);
    return element("button")
        .event("click", [first, second] {
          first.set(1);
          second.set(2);
        })
        .child(text_node(std::to_string(first.get() + second.get())))
        .build();
  };
  Reconciler reconciler{fake_dom};
  ASSERT_TRUE(reconciler.mount(component_of(body), host).has_value());

  fake_dom.fire_browser_event(fake_dom.find_node(host)->child_ids.front(), "click");

  EXPECT_EQ(render_count, 2);
  EXPECT_EQ(fake_dom.describe(host), "<main><button>'3'</button></main>");
}

TEST(EventDispatch, AnElementWithoutAHandlerForTheEventDoesNotSwallowIt) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  int clicks{0};
  int hovers{0};
  Reconciler reconciler{fake_dom};
  ASSERT_TRUE(reconciler
                  .mount(element("button")
                             .event("click", [&clicks] { ++clicks; })
                             .child(element("span")
                                        .event("mouseover", [&hovers] { ++hovers; })
                                        .child(text_node("go"))
                                        .build())
                             .build(),
                         host)
                  .has_value());
  const DomNodeId button = fake_dom.find_node(host)->child_ids.front();
  const DomNodeId span = fake_dom.find_node(button)->child_ids.front();

  fake_dom.fire_browser_event(span, "click");

  EXPECT_EQ(clicks, 1);
  EXPECT_EQ(hovers, 0);
}

TEST(EventDispatch, WhatAHandlerAsksOfTheEventReachesTheDom) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  Reconciler reconciler{fake_dom};
  ASSERT_TRUE(reconciler
                  .mount(element("a")
                             .event("click",
                                    [](Event& event) {
                                      event.prevent_default();
                                      event.stop_propagation();
                                    })
                             .build(),
                         host)
                  .has_value());

  fake_dom.fire_browser_event(fake_dom.find_node(host)->child_ids.front(), "click");

  EXPECT_EQ(fake_dom.prevented_defaults(), 1);
  EXPECT_EQ(fake_dom.stopped_propagations(), 1);
}

TEST(EventDispatch, AnEventThatDoesNotBubbleReachesOnlyItsTarget) {
  FakeDom fake_dom;
  const DomNodeId host = *fake_dom.create_element("main", std::nullopt);
  int leaves{0};
  int other_leaves{0};
  Reconciler reconciler{fake_dom};
  ASSERT_TRUE(reconciler
                  .mount(element("div")
                             .event("mouseleave", [&leaves] { ++leaves; })
                             .child(element("button")
                                        .event("mouseleave", [&other_leaves] { ++other_leaves; })
                                        .build())
                             .child(element("p").build())
                             .build(),
                         host)
                  .has_value());
  const DomNodeId div = fake_dom.find_node(host)->child_ids.front();
  const std::vector<DomNodeId> children = fake_dom.find_node(div)->child_ids;

  fake_dom.fire_browser_event(children.at(0), "mouseleave");
  fake_dom.fire_browser_event(children.at(1), "mouseleave");

  EXPECT_EQ(other_leaves, 1);
  EXPECT_EQ(leaves, 0);
}

TEST(EventDispatch, BrowserClickFiresEachMatchingHandlerOnce) {
  FakeDom fake_dom;
  int root_click_count{0};
  int button_click_count{0};

  Reconciler reconciler{fake_dom};
  auto parent_result = fake_dom.create_element("main", std::nullopt);
  ASSERT_TRUE(parent_result.has_value());
  Node tree = element("div")
                   .event("click", [&root_click_count] { ++root_click_count; })
                   .child(element("button")
                              .event("click", [&button_click_count] { ++button_click_count; })
                              .child(text_node("go"))
                              .build())
                   .build();
  ASSERT_TRUE(reconciler.mount(std::move(tree), *parent_result).has_value());

  const DomNodeId root_id = fake_dom.find_node(*parent_result)->child_ids.front();
  const DomNodeId button_id = fake_dom.find_node(root_id)->child_ids.front();
  fake_dom.fire_browser_event(button_id, "click");

  // Exact-match dispatch: the button's handler runs, the ancestor's
  // does not, and every handler runs once however many capture
  // listeners enclose the target.
  EXPECT_EQ(button_click_count, 1);
  EXPECT_EQ(root_click_count, 0);
}

TEST(EventDispatch, HandlerSeesKeyboardAndModifierData) {
  std::optional<Event> received;
  Mounted mounted{element("input")
                      .event("keydown", [&received](Event& event) { received = event; })
                      .build()};
  ASSERT_TRUE(mounted.mount_result.has_value());
  mounted.dom.fire_browser_event(
      mounted.dom.find_node(mounted.parent)->child_ids.front(), "keydown",
      EventData{.key = "A", .code = "KeyA", .repeat = true,
                .ctrl_pressed = true, .shift_pressed = true,
                .alt_pressed = true, .meta_pressed = true});
  ASSERT_TRUE(received.has_value());
  EXPECT_EQ(received->key(), std::optional<std::string>{"A"});
  EXPECT_EQ(received->code(), std::optional<std::string>{"KeyA"});
  EXPECT_TRUE(received->is_repeat());
  EXPECT_TRUE(received->is_ctrl_pressed());
  EXPECT_TRUE(received->is_shift_pressed());
  EXPECT_TRUE(received->is_alt_pressed());
  EXPECT_TRUE(received->is_meta_pressed());
}

TEST(EventDispatch, HandlerSeesMouseData) {
  std::optional<Event> received;
  Mounted mounted{element("button")
                      .event("click", [&received](Event& event) { received = event; })
                      .build()};
  ASSERT_TRUE(mounted.mount_result.has_value());
  mounted.dom.fire_browser_event(
      mounted.dom.find_node(mounted.parent)->child_ids.front(), "click",
      EventData{.client_x = 12.5, .client_y = 34.5, .page_x = 112.5,
                .page_y = 134.5, .button = 2, .buttons = 6u});
  ASSERT_TRUE(received.has_value());
  EXPECT_EQ(received->client_x(), std::optional<double>{12.5});
  EXPECT_EQ(received->client_y(), std::optional<double>{34.5});
  EXPECT_EQ(received->page_x(), std::optional<double>{112.5});
  EXPECT_EQ(received->page_y(), std::optional<double>{134.5});
  EXPECT_EQ(received->button(), std::optional<int>{2});
  EXPECT_EQ(received->buttons(), std::optional<std::uint32_t>{6u});
  EXPECT_FALSE(received->target_value().has_value());
  EXPECT_FALSE(received->key().has_value());
  EXPECT_FALSE(received->code().has_value());
  EXPECT_FALSE(received->is_repeat());
  EXPECT_FALSE(received->is_ctrl_pressed());
  EXPECT_FALSE(received->is_shift_pressed());
  EXPECT_FALSE(received->is_alt_pressed());
  EXPECT_FALSE(received->is_meta_pressed());
  EXPECT_FALSE(received->checked().has_value());
  EXPECT_FALSE(received->selected().has_value());
  EXPECT_FALSE(received->selected_index().has_value());
  EXPECT_TRUE(received->files().empty());
}

TEST(EventDispatch, HandlerSeesFormStateData) {
  std::optional<Event> received;
  Mounted mounted{element("select")
                      .event("change", [&received](Event& event) { received = event; })
                      .build()};
  ASSERT_TRUE(mounted.mount_result.has_value());
  mounted.dom.fire_browser_event(
      mounted.dom.find_node(mounted.parent)->child_ids.front(), "change",
      EventData{.target_value = "beta", .checked = true, .selected = true,
                .selected_index = 1, .files = {"a.txt", "b.txt"}});
  ASSERT_TRUE(received.has_value());
  EXPECT_EQ(received->target_value(), std::optional<std::string>{"beta"});
  EXPECT_EQ(received->checked(), std::optional<bool>{true});
  EXPECT_EQ(received->selected(), std::optional<bool>{true});
  EXPECT_EQ(received->selected_index(), std::optional<int>{1});
  EXPECT_EQ(received->files(), (std::vector<std::string>{"a.txt", "b.txt"}));
  EXPECT_FALSE(received->key().has_value());
  EXPECT_FALSE(received->code().has_value());
  EXPECT_FALSE(received->is_repeat());
  EXPECT_FALSE(received->is_ctrl_pressed());
  EXPECT_FALSE(received->is_shift_pressed());
  EXPECT_FALSE(received->is_alt_pressed());
  EXPECT_FALSE(received->is_meta_pressed());
  EXPECT_FALSE(received->client_x().has_value());
  EXPECT_FALSE(received->client_y().has_value());
  EXPECT_FALSE(received->page_x().has_value());
  EXPECT_FALSE(received->page_y().has_value());
  EXPECT_FALSE(received->button().has_value());
  EXPECT_FALSE(received->buttons().has_value());
}

TEST(EventDispatch, MultipleHandlersSeeSameEventData) {
  std::optional<std::string> first_key;
  std::optional<bool> first_checked;
  std::optional<std::string> second_key;
  std::optional<bool> second_checked;
  bool second_prevented{false};
  Mounted mounted{
      element("button")
          .event("click",
                 [&first_key, &first_checked](Event& event) {
                   first_key = event.key();
                   first_checked = event.checked();
                 })
          .event("click",
                 [&second_key, &second_checked, &second_prevented](Event& event) {
                   second_key = event.key();
                   second_checked = event.checked();
                   event.prevent_default();
                   second_prevented = event.is_default_prevented();
                 })
          .child(text_node("go"))
          .build()};
  ASSERT_TRUE(mounted.mount_result.has_value());

  mounted.dom.fire_browser_event(mounted.dom.find_node(mounted.parent)->child_ids.front(),
                                  "click", EventData{.key = "Enter", .checked = true});

  EXPECT_EQ(first_key, std::optional<std::string>{"Enter"});
  EXPECT_EQ(second_key, first_key);
  EXPECT_EQ(first_checked, std::optional<bool>{true});
  EXPECT_EQ(second_checked, first_checked);
  EXPECT_TRUE(second_prevented);
  EXPECT_EQ(mounted.dom.prevented_defaults(), 1);
}

TEST(EventDispatch, DirectDispatchCarriesEventData) {
  std::optional<Event> received;
  Mounted mounted{element("input")
                      .event("keydown", [&received](Event& event) { received = event; })
                      .build()};
  ASSERT_TRUE(mounted.mount_result.has_value());

  mounted.reconciler.dispatch_event("keydown", *mounted.mount_result,
                                    Event{EventData{.key = "Q", .shift_pressed = true}});

  ASSERT_TRUE(received.has_value());
  EXPECT_EQ(received->key(), std::optional<std::string>{"Q"});
  EXPECT_TRUE(received->is_shift_pressed());
  EXPECT_FALSE(received->is_ctrl_pressed());
}

TEST(EventDispatch, AbsentEventDataLeavesOptionalFieldsEmpty) {
  std::optional<Event> received;
  Mounted mounted{element("button")
                      .event("click", [&received](Event& event) { received = event; })
                      .build()};
  ASSERT_TRUE(mounted.mount_result.has_value());

  mounted.dom.fire_browser_event(mounted.dom.find_node(mounted.parent)->child_ids.front(),
                                  "click");

  ASSERT_TRUE(received.has_value());
  EXPECT_FALSE(received->target_value().has_value());
  EXPECT_FALSE(received->key().has_value());
  EXPECT_FALSE(received->code().has_value());
  EXPECT_FALSE(received->is_repeat());
  EXPECT_FALSE(received->is_ctrl_pressed());
  EXPECT_FALSE(received->is_shift_pressed());
  EXPECT_FALSE(received->is_alt_pressed());
  EXPECT_FALSE(received->is_meta_pressed());
  EXPECT_FALSE(received->client_x().has_value());
  EXPECT_FALSE(received->client_y().has_value());
  EXPECT_FALSE(received->page_x().has_value());
  EXPECT_FALSE(received->page_y().has_value());
  EXPECT_FALSE(received->button().has_value());
  EXPECT_FALSE(received->buttons().has_value());
  EXPECT_FALSE(received->checked().has_value());
  EXPECT_FALSE(received->selected().has_value());
  EXPECT_FALSE(received->selected_index().has_value());
  EXPECT_TRUE(received->files().empty());
}

TEST(EventDispatch, AllPassiveHandlersAttachPassiveListener) {
  Mounted mounted{
      element("div")
          .event("wheel", [](Event&) {}, true)
          .child(element("button").event("wheel", [](Event&) {}, true).build())
          .build()};
  ASSERT_TRUE(mounted.mount_result.has_value());
  const DomNodeId root = mounted.dom.find_node(mounted.parent)->child_ids.front();
  EXPECT_EQ(mounted.dom.listener_is_passive(root, "wheel"), std::optional<bool>{true});
}

TEST(EventDispatch, OneNonPassiveHandlerMakesListenerNonPassive) {
  Mounted mounted{
      element("div")
          .event("wheel", [](Event&) {}, true)
          .child(element("button").event("wheel", [](Event&) {}).build())
          .build()};
  ASSERT_TRUE(mounted.mount_result.has_value());
  const DomNodeId root = mounted.dom.find_node(mounted.parent)->child_ids.front();
  EXPECT_EQ(mounted.dom.listener_is_passive(root, "wheel"), std::optional<bool>{false});
}

TEST(EventDispatch, TwoPassiveHandlersOnSameElementAttachPassiveListener) {
  Mounted mounted{element("div")
                      .event("wheel", [](Event&) {}, true)
                      .event("wheel", [](Event&) {}, true)
                      .build()};
  ASSERT_TRUE(mounted.mount_result.has_value());
  const DomNodeId root = mounted.dom.find_node(mounted.parent)->child_ids.front();
  EXPECT_EQ(mounted.dom.listener_is_passive(root, "wheel"), std::optional<bool>{true});
}

TEST(EventDispatch, PassiveAndNonPassiveHandlersOnSameElementAttachNonPassiveListener) {
  Mounted mounted{element("div")
                      .event("wheel", [](Event&) {}, true)
                      .event("wheel", [](Event&) {})
                      .build()};
  ASSERT_TRUE(mounted.mount_result.has_value());
  const DomNodeId root = mounted.dom.find_node(mounted.parent)->child_ids.front();
  EXPECT_EQ(mounted.dom.listener_is_passive(root, "wheel"), std::optional<bool>{false});
}

TEST(EventDispatch, UpdatingToNonPassiveReattachesListener) {
  int calls{0};
  auto tree = [&calls](bool child_passive) {
    return element("div")
        .event("wheel", [&calls] { ++calls; }, true)
        .child(element("button").event("wheel", [&calls] { ++calls; }, child_passive).build())
        .build();
  };
  Mounted mounted{tree(true)};
  ASSERT_TRUE(mounted.mount_result.has_value());
  const DomNodeId root = mounted.dom.find_node(mounted.parent)->child_ids.front();
  ASSERT_EQ(mounted.dom.listener_is_passive(root, "wheel"), std::optional<bool>{true});
  ASSERT_EQ(mounted.dom.set_event_listener_call_count(), 1u);

  ASSERT_TRUE(mounted.reconciler.update(tree(false)).has_value());
  EXPECT_EQ(mounted.dom.listener_is_passive(root, "wheel"), std::optional<bool>{false});
  EXPECT_EQ(mounted.dom.set_event_listener_call_count(), 2u);

  mounted.dom.fire_browser_event(mounted.dom.find_node(root)->child_ids.front(), "wheel");
  EXPECT_EQ(calls, 1);
}

TEST(EventDispatch, UpdatingWithUnchangedPassiveFlagDoesNotReattachListener) {
  int first_calls{0};
  int second_calls{0};
  auto tree = [&first_calls, &second_calls](bool use_second_handler) {
    return element("div")
        .event("wheel",
               [&first_calls, &second_calls, use_second_handler](Event&) {
                 if (use_second_handler) {
                   ++second_calls;
                 } else {
                   ++first_calls;
                 }
               },
               true)
        .build();
  };
  Mounted mounted{tree(false)};
  ASSERT_TRUE(mounted.mount_result.has_value());
  const DomNodeId root = mounted.dom.find_node(mounted.parent)->child_ids.front();
  ASSERT_EQ(mounted.dom.listener_is_passive(root, "wheel"), std::optional<bool>{true});
  ASSERT_EQ(mounted.dom.set_event_listener_call_count(), 1u);

  ASSERT_TRUE(mounted.reconciler.update(tree(true)).has_value());
  EXPECT_EQ(mounted.dom.set_event_listener_call_count(), 1u);

  mounted.dom.fire_browser_event(root, "wheel");
  EXPECT_EQ(first_calls, 0);
  EXPECT_EQ(second_calls, 1);
}

TEST(EventDispatch, RemovingLastHandlerDetachesListener) {
  Mounted mounted{element("button").event("wheel", [](Event&) {}, true).build()};
  ASSERT_TRUE(mounted.mount_result.has_value());
  const DomNodeId button = mounted.dom.find_node(mounted.parent)->child_ids.front();
  ASSERT_TRUE(mounted.dom.has_listener(button, "wheel"));

  ASSERT_TRUE(mounted.reconciler.update(element("button").build()).has_value());
  EXPECT_FALSE(mounted.dom.has_listener(button, "wheel"));
  EXPECT_EQ(mounted.dom.listener_is_passive(button, "wheel"), std::nullopt);
}

TEST(EventDispatch, RemovingChildHandlerRecomputesRootListener) {
  Mounted mounted{element("div")
                      .event("wheel", [](Event&) {}, true)
                      .child(element("button").event("wheel", [](Event&) {}).build())
                      .build()};
  ASSERT_TRUE(mounted.mount_result.has_value());
  const DomNodeId root = mounted.dom.find_node(mounted.parent)->child_ids.front();
  ASSERT_EQ(mounted.dom.listener_is_passive(root, "wheel"), std::optional<bool>{false});

  ASSERT_TRUE(mounted.reconciler
                  .update(element("div").event("wheel", [](Event&) {}, true).build())
                  .has_value());
  EXPECT_TRUE(mounted.dom.has_listener(root, "wheel"));
  EXPECT_EQ(mounted.dom.listener_is_passive(root, "wheel"), std::optional<bool>{true});
}

TEST(EventDispatch, RemovingLastPassiveHandlerRemovesPassiveListener) {
  Mounted mounted{element("button").event("wheel", [](Event&) {}, true).build()};
  ASSERT_TRUE(mounted.mount_result.has_value());
  const DomNodeId button = mounted.dom.find_node(mounted.parent)->child_ids.front();
  ASSERT_EQ(mounted.dom.listener_is_passive(button, "wheel"), std::optional<bool>{true});

  ASSERT_TRUE(mounted.reconciler.remove().has_value());
  EXPECT_FALSE(mounted.dom.has_listener(button, "wheel"));
  EXPECT_EQ(mounted.dom.listener_is_passive(button, "wheel"), std::nullopt);
}

TEST(EventDispatch, PassiveFlagIsDecidedPerCaptureRootAcrossAPortal) {
  FakeDom fake_dom;

  auto parent_result = fake_dom.create_element("main", std::nullopt);
  ASSERT_TRUE(parent_result.has_value());
  auto host_result = fake_dom.create_element("section", std::nullopt);
  ASSERT_TRUE(host_result.has_value());

  Reconciler reconciler{fake_dom};
  Node tree = element("div")
                  .event("wheel", [](Event&) {}, true)
                  .child(portal(element("button").event("wheel", [](Event&) {}).build(),
                                *host_result))
                  .build();
  ASSERT_TRUE(reconciler.mount(std::move(tree), *parent_result).has_value());

  // The portal breaks the capture root: the div answers for its own
  // zone and the portal's button for its own. Each listener takes
  // the passive flag of its own zone only, so the non-passive
  // binding in the portal must not make the div's listener
  // non-passive, nor the div's passive binding make the button's
  // listener passive.
  const DomNodeId passive_root = fake_dom.find_node(*parent_result)->child_ids.front();
  const DomNodeId non_passive_root = fake_dom.find_node(*host_result)->child_ids.front();
  EXPECT_TRUE(fake_dom.has_listener(passive_root, "wheel"));
  EXPECT_TRUE(fake_dom.has_listener(non_passive_root, "wheel"));
  EXPECT_EQ(fake_dom.listener_is_passive(passive_root, "wheel"), std::optional<bool>{true});
  EXPECT_EQ(fake_dom.listener_is_passive(non_passive_root, "wheel"), std::optional<bool>{false});
}

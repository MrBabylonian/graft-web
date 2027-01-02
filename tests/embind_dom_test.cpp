// Embind Dom test: a wasm module loaded by a real browser through
// Playwright. Exercises the browser-API-backed Dom against the live
// document and history. Built only when GRAFT_ENABLE_EMBIND=ON.
// Results are published on window._result for the Playwright
// spec to read.
#include <emscripten/bind.h>
#include <iostream>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#include "graft/dom.hpp"
#include "graft/embind_dom.hpp"
#include "graft/fetch_browser.hpp"

using namespace graft;
using emscripten::val;

// Wraps a listener body that asks nothing of the event.
template <typename Body>
static DomEventListener listening(Body body) {
  return [body](const std::vector<DomNodeId>& lineage, EventData event_data) mutable {
    body(lineage, std::move(event_data));
    return EventOutcome{};
  };
}

static std::string failure_;


static void publish(const std::string& text) {
  val::global().set("_result", val(text));
}

#define CHECK(cond)                                                   \
  do {                                                                \
    if (!(cond)) {                                                    \
      failure_ = std::string("FAIL line ") + std::to_string(__LINE__) + \
                 ": " #cond;                                          \
      publish(failure_);                                              \
      return 1;                                                       \
    }                                                                 \
  } while (0)

int main() {
  // Nothing installs a source before main runs, so this first call
  // returns true and installs the one browser source.
  CHECK(graft::install_browser_fetch());

  BrowserDom dom;

  // BrowserDom construction calls install_browser_fetch() too and
  // ignores its return, so both calls return false: the same source
  // stays installed and is not replaced.
  CHECK(!graft::install_browser_fetch());
  CHECK(!graft::install_browser_fetch());

  // Element creation with and without namespace.
  auto div = dom.create_element("div", std::nullopt);
  CHECK(div.has_value());
  auto svg_root = dom.create_element("svg", "http://www.w3.org/2000/svg");
  CHECK(svg_root.has_value());

  // Text node.
  auto text = dom.create_text("hello");
  CHECK(text.has_value());

  // Attributes: string and boolean presence semantics.
  CHECK(dom.set_attribute(*div, "class", "card").has_value());
  auto class_value = dom.get_attribute(*div, "class");
  CHECK(class_value.has_value() && class_value->has_value() && class_value->value() == "card");
  CHECK(dom.set_boolean_attribute(*div, "disabled", true).has_value());
  CHECK(dom.get_attribute(*div, "disabled").value().has_value());
  CHECK(dom.set_boolean_attribute(*div, "disabled", false).has_value());
  CHECK(!dom.get_attribute(*div, "disabled").value().has_value());

  // Tree manipulation: append, insert before, remove.
  auto child_a = dom.create_text("a");
  auto child_b = dom.create_text("b");
  CHECK(dom.append_child(*div, *child_a).has_value());
  CHECK(dom.insert_child(*div, *child_b, std::nullopt).has_value());
  CHECK(dom.remove_child(*div, *child_a).has_value());

  // History.
  CHECK(dom.push_history("/counter?x=1").has_value());
  auto url = dom.current_url();
  CHECK(url.has_value() && url->find("/counter") != std::string::npos);
  CHECK(dom.replace_history("/other").has_value());
  dom.go_history(-1);

  // Capture-phase listener: a click on a descendant fires with the
  // event target's node id and value; the listener is attached once
  // per (node, event type).
  int fired = 0;
  DomNodeId seen_target{};
  std::optional<std::string> seen_value;
  auto button = dom.create_element("button", std::nullopt);
  CHECK(button.has_value());
  auto label = dom.create_text("go");
  CHECK(dom.append_child(*button, *label).has_value());
  CHECK(dom.append_child(*div, *button).has_value());
  // Attach the subtree to the live document so querySelector finds
  // it; the registry's val is the same object the document holds.
  val page_body = val::global()["document"]["body"];
  page_body.call<void>("appendChild", dom.node_val(*div));
  CHECK(dom.set_event_listener(*div, "click",
                               listening([&](const std::vector<DomNodeId>& lineage, EventData event_data) {
                                 ++fired;
                                 seen_target = lineage.empty() ? DomNodeId{} : lineage.front();
                                 seen_value = std::move(event_data.target_value);
                               }))
            .has_value());
  // The identity token the dom hands out names the listener root;
  // resolving it must land on the div itself.
  auto div_identity = dom.node_identity(*div);
  CHECK(div_identity.has_value() && div_identity->has_value());
  CHECK(div_identity->value().value == div->value);

  // Dispatch a real click through the live document.
  val owner_document = val::global()["document"];
  val button_val = owner_document.call<val>("querySelector", std::string("button"));
  CHECK(!button_val.isUndefined());
  button_val.call<void>("click");
  CHECK(fired == 1);
  CHECK(seen_target == *div);
  CHECK(seen_value.has_value());

  // Replacing the listener on the same (node, event type) must
  // detach the previous JS handler: one fire per click, from the
  // replacement only.
  int replace_fired = 0;
  CHECK(dom.set_event_listener(*div, "click",
                               listening([&](const std::vector<DomNodeId>&, EventData) { ++replace_fired; }))
            .has_value());
  button_val.call<void>("click");
  CHECK(fired == 1);
  CHECK(replace_fired == 1);

  // Detaching by setting an empty listener removes the handler:
  // further clicks fire nothing.
  CHECK(dom.set_event_listener(*div, "click",
                               listening([](const std::vector<DomNodeId>&, EventData) {}))
            .has_value());
  button_val.call<void>("click");
  CHECK(replace_fired == 1);

  // Several listeners at once: a second event type on the same node
  // and a listener on another node each keep their own handler, so
  // an event runs only the listener it belongs to.
  int div_clicks = 0;
  int div_inputs = 0;
  int second_clicks = 0;
  CHECK(dom.set_event_listener(*div, "click",
                               listening([&](const std::vector<DomNodeId>&, EventData) { ++div_clicks; }))
            .has_value());
  CHECK(dom.set_event_listener(*div, "input",
                               listening([&](const std::vector<DomNodeId>&, EventData) { ++div_inputs; }))
            .has_value());
  auto second_root = dom.create_element("section", std::nullopt);
  auto second_button = dom.create_element("button", std::nullopt);
  CHECK(second_root.has_value() && second_button.has_value());
  CHECK(dom.append_child(*second_root, *second_button).has_value());
  page_body.call<void>("appendChild", dom.node_val(*second_root));
  CHECK(dom.set_event_listener(*second_root, "click",
                               listening([&](const std::vector<DomNodeId>&, EventData) { ++second_clicks; }))
            .has_value());
  button_val.call<void>("click");
  CHECK(div_clicks == 1 && div_inputs == 0 && second_clicks == 0);
  button_val.call<void>("dispatchEvent",
                        val::global("Event").new_(std::string{"input"}));
  CHECK(div_clicks == 1 && div_inputs == 1 && second_clicks == 0);
  dom.node_val(*second_button).call<void>("click");
  CHECK(div_clicks == 1 && div_inputs == 1 && second_clicks == 1);

  // Placement: insert_child puts a node before its sibling, and
  // placing a node that already has a parent moves it. The native
  // fake dom behaves the same way.
  auto order_host = dom.create_element("section", std::nullopt);
  auto order_a = dom.create_text("a");
  auto order_b = dom.create_text("b");
  auto order_c = dom.create_text("c");
  CHECK(order_host.has_value() && order_a.has_value() && order_b.has_value() && order_c.has_value());
  CHECK(dom.append_child(*order_host, *order_a).has_value());
  CHECK(dom.append_child(*order_host, *order_b).has_value());
  CHECK(dom.insert_child(*order_host, *order_c, *order_a).has_value());
  CHECK(dom.node_val(*order_host)["textContent"].as<std::string>() == "cab");
  CHECK(dom.append_child(*order_host, *order_c).has_value());
  CHECK(dom.node_val(*order_host)["textContent"].as<std::string>() == "abc");
  CHECK(dom.insert_child(*order_host, *order_c, *order_a).has_value());
  CHECK(dom.node_val(*order_host)["textContent"].as<std::string>() == "cab");

  // Existing markup: child_nodes reports elements, text and comments
  // in order and registers them so the ids work like any other.
  auto markup_host = dom.create_element("div", std::nullopt);
  CHECK(markup_host.has_value());
  dom.node_val(*markup_host).set("innerHTML", std::string{"<p>x</p>y<!--m--><b></b>"});
  auto markup_children = dom.child_nodes(*markup_host);
  CHECK(markup_children.has_value() && markup_children->size() == 4);
  CHECK((*markup_children)[0].kind == DomChildKind::Element && (*markup_children)[0].tag_name == "p");
  CHECK((*markup_children)[1].kind == DomChildKind::Text && (*markup_children)[1].text_content == "y");
  CHECK((*markup_children)[2].kind == DomChildKind::Comment && (*markup_children)[2].text_content == "m");
  CHECK((*markup_children)[3].kind == DomChildKind::Element && (*markup_children)[3].tag_name == "b");
  CHECK(dom.set_attribute((*markup_children)[0].id, "class", "k").has_value());
  CHECK(dom.node_val(*markup_host)["firstElementChild"]
            .call<val>("getAttribute", std::string{"class"})
            .as<std::string>() == "k");

  // Foreign-namespace elements keep their case in the local name.
  dom.node_val(*markup_host).set("innerHTML", std::string{"<svg><linearGradient></linearGradient></svg>"});
  auto svg_children = dom.child_nodes(*markup_host);
  CHECK(svg_children.has_value() && svg_children->size() == 1);
  auto gradient_children = dom.child_nodes((*svg_children)[0].id);
  CHECK(gradient_children.has_value() && gradient_children->size() == 1);
  CHECK((*gradient_children)[0].tag_name == "linearGradient");

  // An element already in the page can serve as a host.
  CHECK(dom.set_attribute(*markup_host, "id", "known-host").has_value());
  page_body.call<void>("appendChild", dom.node_val(*markup_host));
  auto found_host = dom.find_element_by_id("known-host");
  CHECK(found_host.has_value());
  CHECK(dom.node_val(*found_host).strictlyEquals(dom.node_val(*markup_host)));
  CHECK(!dom.find_element_by_id("no-such-element").has_value());

  // A list item's `value` is a number: the listener still runs, and
  // reports no text value.
  auto list_item = dom.create_element("li", std::nullopt);
  CHECK(list_item.has_value());
  page_body.call<void>("appendChild", dom.node_val(*list_item));
  int item_clicks = 0;
  bool item_had_value = true;
  CHECK(dom.set_event_listener(*list_item, "click",
                               listening([&](const std::vector<DomNodeId>&, EventData event_data) {
                                 ++item_clicks;
                                 item_had_value = event_data.target_value.has_value();
                               }))
            .has_value());
  dom.node_val(*list_item).call<void>("click");
  CHECK(item_clicks == 1 && !item_had_value);

  // Two doms on one page each run their own handlers.
  BrowserDom other_dom;
  auto own_root = dom.create_element("article", std::nullopt);
  auto other_root = other_dom.create_element("article", std::nullopt);
  CHECK(own_root.has_value() && other_root.has_value());
  page_body.call<void>("appendChild", dom.node_val(*own_root));
  page_body.call<void>("appendChild", other_dom.node_val(*other_root));
  int own_clicks = 0;
  int other_clicks = 0;
  CHECK(dom.set_event_listener(*own_root, "click",
                               listening([&](const std::vector<DomNodeId>&, EventData) {
                                 ++own_clicks;
                               }))
            .has_value());
  CHECK(other_dom
            .set_event_listener(*other_root, "click",
                               listening([&](const std::vector<DomNodeId>&, EventData) {
                                  ++other_clicks;
                                }))
            .has_value());
  other_dom.node_val(*other_root).call<void>("click");
  CHECK(own_clicks == 0 && other_clicks == 1);
  dom.node_val(*own_root).call<void>("click");
  CHECK(own_clicks == 1 && other_clicks == 1);

  // Nested apps from different doms: each reads only its own stamps.
  auto outer_box = dom.create_element("aside", std::nullopt);
  auto inner_button = other_dom.create_element("button", std::nullopt);
  CHECK(outer_box.has_value() && inner_button.has_value());
  page_body.call<void>("appendChild", dom.node_val(*outer_box));
  dom.node_val(*outer_box).call<void>("appendChild", other_dom.node_val(*inner_button));
  CHECK(dom.node_identity(*outer_box).has_value());
  CHECK(other_dom.node_identity(*inner_button).has_value());
  std::vector<DomNodeId> outer_saw;
  std::vector<DomNodeId> inner_saw;
  CHECK(dom.set_event_listener(*outer_box, "click",
                               listening([&](const std::vector<DomNodeId>& lineage, EventData) {
                                 outer_saw = lineage;
                               }))
            .has_value());
  CHECK(other_dom
            .set_event_listener(*inner_button, "click",
                               listening([&](const std::vector<DomNodeId>& lineage, EventData) {
                                  inner_saw = lineage;
                                }))
            .has_value());
  other_dom.node_val(*inner_button).call<void>("click");
  CHECK(outer_saw.size() == 1 && outer_saw.front() == *outer_box);
  CHECK(inner_saw.size() == 1 && inner_saw.front() == *inner_button);

  // The listener is told every stamped node above the target, and a
  // stamp it did not write is passed over.
  auto outer = dom.create_element("nav", std::nullopt);
  auto inner = dom.create_element("em", std::nullopt);
  CHECK(outer.has_value() && inner.has_value());
  CHECK(dom.append_child(*outer, *inner).has_value());
  page_body.call<void>("appendChild", dom.node_val(*outer));
  CHECK(dom.node_identity(*outer).has_value());
  CHECK(dom.set_attribute(*inner, "data-graft-id", "not-a-number").has_value());
  std::vector<DomNodeId> reported;
  CHECK(dom.set_event_listener(*outer, "click",
                               listening([&](const std::vector<DomNodeId>& lineage, EventData) {
                                 reported = lineage;
                               }))
            .has_value());
  dom.node_val(*inner).call<void>("click");
  CHECK(reported.size() == 1 && reported.front() == *outer);

  // An event that does not bubble belongs to its target alone: an
  // ancestor's identity is not reported for it.
  auto menu = dom.create_element("menu", std::nullopt);
  auto entry = dom.create_element("a", std::nullopt);
  CHECK(menu.has_value() && entry.has_value());
  CHECK(dom.append_child(*menu, *entry).has_value());
  page_body.call<void>("appendChild", dom.node_val(*menu));
  CHECK(dom.node_identity(*menu).has_value());
  std::vector<DomNodeId> told{*menu};
  CHECK(dom.set_event_listener(*menu, "mouseleave",
                               listening([&](const std::vector<DomNodeId>& lineage,
                                             EventData) { told = lineage; }))
            .has_value());
  dom.node_val(*entry).call<bool>("dispatchEvent",
                                  val::global("Event").new_(std::string{"mouseleave"}));
  CHECK(told.empty());

  // An event a handler raises does not take over the outer event.
  auto raiser = dom.create_element("button", std::nullopt);
  auto raised = dom.create_element("output", std::nullopt);
  CHECK(raiser.has_value() && raised.has_value());
  page_body.call<void>("appendChild", dom.node_val(*raiser));
  page_body.call<void>("appendChild", dom.node_val(*raised));
  CHECK(dom.set_event_listener(*raised, "ping",
                               listening([](const std::vector<DomNodeId>&, EventData) {}))
            .has_value());
  CHECK(dom.set_event_listener(*raiser, "click",
                               [&](const std::vector<DomNodeId>&, EventData) {
                                 dom.node_val(*raised).call<bool>(
                                     "dispatchEvent",
                                     val::global("Event").new_(std::string{"ping"}));
                                 return EventOutcome{.prevents_default = true};
                               })
            .has_value());
  val cancelable = val::object();
  cancelable.set("cancelable", true);
  val click = val::global("Event").new_(std::string{"click"}, cancelable);
  CHECK(!dom.node_val(*raiser).call<bool>("dispatchEvent", click));

  // Event data: keyboard fields and modifiers.
  auto key_input = dom.create_element("input", std::nullopt);
  CHECK(key_input.has_value());
  page_body.call<void>("appendChild", dom.node_val(*key_input));
  CHECK(dom.node_identity(*key_input).has_value());
  EventData key_data;
  CHECK(dom.set_event_listener(
                *key_input, "keydown",
                listening([&](const std::vector<DomNodeId>&, EventData event_data) {
                  key_data = std::move(event_data);
                }))
            .has_value());
  val key_init = val::object();
  key_init.set("key", std::string{"A"});
  key_init.set("code", std::string{"KeyA"});
  key_init.set("repeat", true);
  key_init.set("ctrlKey", true);
  key_init.set("shiftKey", true);
  key_init.set("altKey", true);
  key_init.set("metaKey", true);
  val keyboard_event = val::global("KeyboardEvent").new_(std::string{"keydown"}, key_init);
  CHECK(dom.node_val(*key_input).call<bool>("dispatchEvent", keyboard_event));
  CHECK(key_data.key == std::optional<std::string>{"A"});
  CHECK(key_data.code == std::optional<std::string>{"KeyA"});
  CHECK(key_data.repeat && key_data.ctrl_pressed && key_data.shift_pressed &&
        key_data.alt_pressed && key_data.meta_pressed);
  val plain_key_init = val::object();
  plain_key_init.set("key", std::string{"B"});
  plain_key_init.set("code", std::string{"KeyB"});
  plain_key_init.set("repeat", false);
  plain_key_init.set("ctrlKey", false);
  plain_key_init.set("shiftKey", false);
  plain_key_init.set("altKey", false);
  plain_key_init.set("metaKey", false);
  CHECK(dom.node_val(*key_input).call<bool>(
      "dispatchEvent",
      val::global("KeyboardEvent").new_(std::string{"keydown"}, plain_key_init)));
  CHECK(key_data.key == std::optional<std::string>{"B"});
  CHECK(key_data.code == std::optional<std::string>{"KeyB"});
  CHECK(!key_data.repeat && !key_data.ctrl_pressed && !key_data.shift_pressed &&
        !key_data.alt_pressed && !key_data.meta_pressed);

  // Event data: mouse and pointer fields.
  auto click_target = dom.create_element("button", std::nullopt);
  CHECK(click_target.has_value());
  page_body.call<void>("appendChild", dom.node_val(*click_target));
  CHECK(dom.node_identity(*click_target).has_value());
  EventData mouse_data;
  CHECK(dom.set_event_listener(
                *click_target, "click",
                listening([&](const std::vector<DomNodeId>&, EventData event_data) {
                  mouse_data = std::move(event_data);
                }))
            .has_value());
  val mouse_init = val::object();
  mouse_init.set("bubbles", true);
  mouse_init.set("clientX", 12);
  mouse_init.set("clientY", 34);
  mouse_init.set("button", 2);
  mouse_init.set("buttons", 6);
  CHECK(dom.node_val(*click_target).call<bool>(
      "dispatchEvent",
      val::global("MouseEvent").new_(std::string{"click"}, mouse_init)));
  CHECK(mouse_data.client_x == std::optional<double>{12.0});
  CHECK(mouse_data.client_y == std::optional<double>{34.0});
  CHECK(mouse_data.page_x.has_value());
  CHECK(mouse_data.page_y.has_value());
  CHECK(mouse_data.button == std::optional<int>{2});
  CHECK(mouse_data.buttons == std::optional<std::uint32_t>{6u});
  CHECK(!mouse_data.key.has_value() && !mouse_data.code.has_value());
  CHECK(!mouse_data.repeat && !mouse_data.ctrl_pressed && !mouse_data.shift_pressed &&
        !mouse_data.alt_pressed && !mouse_data.meta_pressed);
  CHECK(!mouse_data.checked.has_value() && !mouse_data.selected.has_value() &&
        !mouse_data.selected_index.has_value() && mouse_data.files.empty());
  val fractional_mouse_event = val::global("Event").new_(std::string{"click"});
  fractional_mouse_event.set("clientX", 12.5);
  fractional_mouse_event.set("clientY", 34.5);
  fractional_mouse_event.set("pageX", 112.5);
  fractional_mouse_event.set("pageY", 134.5);
  CHECK(dom.node_val(*click_target).call<bool>("dispatchEvent", fractional_mouse_event));
  CHECK(mouse_data.client_x == std::optional<double>{12.5});
  CHECK(mouse_data.client_y == std::optional<double>{34.5});
  CHECK(mouse_data.page_x == std::optional<double>{112.5});
  CHECK(mouse_data.page_y == std::optional<double>{134.5});
  val guarded_mouse_event = val::global("Event").new_(std::string{"click"});
  guarded_mouse_event.set("clientX", std::numeric_limits<double>::quiet_NaN());
  guarded_mouse_event.set("clientY", std::numeric_limits<double>::infinity());
  guarded_mouse_event.set("pageX", -std::numeric_limits<double>::infinity());
  guarded_mouse_event.set("pageY", 2.5);
  guarded_mouse_event.set("button", 1.5);
  guarded_mouse_event.set("buttons", -1);
  CHECK(dom.node_val(*click_target).call<bool>("dispatchEvent", guarded_mouse_event));
  CHECK(!mouse_data.client_x.has_value());
  CHECK(!mouse_data.client_y.has_value());
  CHECK(!mouse_data.page_x.has_value());
  CHECK(mouse_data.page_y == std::optional<double>{2.5});
  CHECK(!mouse_data.button.has_value());
  CHECK(!mouse_data.buttons.has_value());
  val out_of_range_mouse_event = val::global("Event").new_(std::string{"click"});
  out_of_range_mouse_event.set("button", 2147483648.0);
  out_of_range_mouse_event.set("buttons", 4294967296.0);
  CHECK(dom.node_val(*click_target).call<bool>("dispatchEvent", out_of_range_mouse_event));
  CHECK(!mouse_data.button.has_value());
  CHECK(!mouse_data.buttons.has_value());
  val bound_mouse_event = val::global("Event").new_(std::string{"click"});
  bound_mouse_event.set("button", std::numeric_limits<int>::min());
  bound_mouse_event.set("buttons", std::numeric_limits<std::uint32_t>::max());
  CHECK(dom.node_val(*click_target).call<bool>("dispatchEvent", bound_mouse_event));
  CHECK(mouse_data.button == std::optional<int>{std::numeric_limits<int>::min()});
  CHECK(mouse_data.buttons == std::optional<std::uint32_t>{
                                   std::numeric_limits<std::uint32_t>::max()});

  // Event data: form state for checkbox, select, option and files.
  auto check_input = dom.create_element("input", std::nullopt);
  CHECK(check_input.has_value());
  CHECK(dom.set_attribute(*check_input, "type", "checkbox").has_value());
  page_body.call<void>("appendChild", dom.node_val(*check_input));
  EventData check_data;
  CHECK(dom.set_event_listener(
                *check_input, "change",
                listening([&](const std::vector<DomNodeId>&, EventData event_data) {
                  check_data = std::move(event_data);
                }))
            .has_value());
  val change_init = val::object();
  change_init.set("bubbles", true);
  dom.node_val(*check_input).set("checked", true);
  CHECK(dom.node_val(*check_input).call<bool>(
      "dispatchEvent", val::global("Event").new_(std::string{"change"}, change_init)));
  CHECK(check_data.checked == std::optional<bool>{true});
  dom.node_val(*check_input).set("checked", false);
  CHECK(dom.node_val(*check_input).call<bool>(
      "dispatchEvent", val::global("Event").new_(std::string{"change"}, change_init)));
  CHECK(check_data.checked == std::optional<bool>{false});

  auto select_element = dom.create_element("select", std::nullopt);
  CHECK(select_element.has_value());
  page_body.call<void>("appendChild", dom.node_val(*select_element));
  val select_node = dom.node_val(*select_element);
  select_node.set("innerHTML", std::string{
      "<option value=\"alpha\">alpha</option><option value=\"beta\">beta</option>"});
  select_node.set("selectedIndex", 1);
  EventData select_data;
  CHECK(dom.set_event_listener(
                *select_element, "change",
                listening([&](const std::vector<DomNodeId>&, EventData event_data) {
                  select_data = std::move(event_data);
                }))
            .has_value());
  CHECK(select_node.call<bool>(
      "dispatchEvent", val::global("Event").new_(std::string{"change"}, change_init)));
  CHECK(select_data.target_value == std::optional<std::string>{"beta"});
  CHECK(select_data.selected_index == std::optional<int>{1});

  auto option_element = dom.create_element("option", std::nullopt);
  CHECK(option_element.has_value());
  page_body.call<void>("appendChild", dom.node_val(*option_element));
  val option_node = dom.node_val(*option_element);
  option_node.set("selected", true);
  EventData option_data;
  CHECK(dom.set_event_listener(
                *option_element, "change",
                listening([&](const std::vector<DomNodeId>&, EventData event_data) {
                  option_data = std::move(event_data);
                }))
            .has_value());
  CHECK(option_node.call<bool>(
      "dispatchEvent", val::global("Event").new_(std::string{"change"}, change_init)));
  CHECK(option_data.selected == std::optional<bool>{true});
  option_node.set("selected", false);
  CHECK(option_node.call<bool>(
      "dispatchEvent", val::global("Event").new_(std::string{"change"}, change_init)));
  CHECK(option_data.selected == std::optional<bool>{false});

  auto upload_input = dom.create_element("input", std::nullopt);
  CHECK(upload_input.has_value());
  CHECK(dom.set_attribute(*upload_input, "type", "file").has_value());
  CHECK(dom.set_boolean_attribute(*upload_input, "multiple", true).has_value());
  page_body.call<void>("appendChild", dom.node_val(*upload_input));
  EventData upload_data;
  CHECK(dom.set_event_listener(
                *upload_input, "change",
                listening([&](const std::vector<DomNodeId>&, EventData event_data) {
                  upload_data = std::move(event_data);
                }))
            .has_value());
  val upload_node = dom.node_val(*upload_input);
  CHECK(upload_node.call<bool>(
      "dispatchEvent", val::global("Event").new_(std::string{"change"}, change_init)));
  CHECK(upload_data.files.empty());
  val transfer = val::global("DataTransfer").new_();
  val transfer_items = transfer["items"];
  val empty_file_parts = val::array();
  transfer_items.call<void>("add",
                            val::global("File").new_(empty_file_parts, std::string{"one.txt"}));
  transfer_items.call<void>("add",
                            val::global("File").new_(empty_file_parts, std::string{"two.txt"}));
  upload_node.set("files", transfer["files"]);
  CHECK(upload_node.call<bool>(
      "dispatchEvent", val::global("Event").new_(std::string{"change"}, change_init)));
  const std::vector<std::string> expected_upload_names{"one.txt", "two.txt"};
  CHECK(upload_data.files == expected_upload_names);

  // Event data: wrong JavaScript property types fall back to empty,
  // false or an empty list; a plain event has none of the fields.
  auto plain_target = dom.create_element("div", std::nullopt);
  CHECK(plain_target.has_value());
  page_body.call<void>("appendChild", dom.node_val(*plain_target));
  EventData plain_data;
  CHECK(dom.set_event_listener(
                *plain_target, "ping",
                listening([&](const std::vector<DomNodeId>&, EventData event_data) {
                  plain_data = std::move(event_data);
                }))
            .has_value());
  CHECK(dom.node_val(*plain_target).call<bool>(
      "dispatchEvent", val::global("Event").new_(std::string{"ping"})));
  CHECK(!plain_data.target_value.has_value());
  CHECK(!plain_data.key.has_value());
  CHECK(!plain_data.code.has_value());
  CHECK(!plain_data.repeat && !plain_data.ctrl_pressed && !plain_data.shift_pressed &&
        !plain_data.alt_pressed && !plain_data.meta_pressed);
  CHECK(!plain_data.client_x.has_value() && !plain_data.client_y.has_value());
  CHECK(!plain_data.page_x.has_value() && !plain_data.page_y.has_value());
  CHECK(!plain_data.button.has_value() && !plain_data.buttons.has_value());
  CHECK(!plain_data.checked.has_value() && !plain_data.selected.has_value());
  CHECK(!plain_data.selected_index.has_value());
  CHECK(plain_data.files.empty());

  auto wrong_target = dom.create_element("div", std::nullopt);
  CHECK(wrong_target.has_value());
  page_body.call<void>("appendChild", dom.node_val(*wrong_target));
  EventData wrong_data;
  CHECK(dom.set_event_listener(
                *wrong_target, "ping",
                listening([&](const std::vector<DomNodeId>&, EventData event_data) {
                  wrong_data = std::move(event_data);
                }))
            .has_value());
  val wrong_target_node = dom.node_val(*wrong_target);
  wrong_target_node.set("value", 7);
  wrong_target_node.set("checked", std::string{"yes"});
  wrong_target_node.set("selected", 1);
  wrong_target_node.set("selectedIndex", std::string{"2"});
  wrong_target_node.set("files", 7);
  val wrong_event = val::global("Event").new_(std::string{"ping"});
  wrong_event.set("key", 7);
  wrong_event.set("code", true);
  wrong_event.set("repeat", std::string{"true"});
  wrong_event.set("ctrlKey", 1);
  wrong_event.set("shiftKey", std::string{"yes"});
  wrong_event.set("altKey", std::string{"no"});
  wrong_event.set("metaKey", std::string{"yes"});
  wrong_event.set("clientX", std::string{"12"});
  wrong_event.set("clientY", std::string{"x"});
  wrong_event.set("pageX", 4);
  wrong_event.set("pageY", 5);
  wrong_event.set("button", std::string{"0"});
  wrong_event.set("buttons", true);
  CHECK(wrong_target_node.call<bool>("dispatchEvent", wrong_event));
  CHECK(!wrong_data.target_value.has_value());
  CHECK(!wrong_data.key.has_value());
  CHECK(!wrong_data.code.has_value());
  CHECK(!wrong_data.repeat && !wrong_data.ctrl_pressed && !wrong_data.shift_pressed &&
        !wrong_data.alt_pressed && !wrong_data.meta_pressed);
  CHECK(!wrong_data.client_x.has_value() && !wrong_data.client_y.has_value());
  CHECK(wrong_data.page_x == std::optional<double>{4.0});
  CHECK(wrong_data.page_y == std::optional<double>{5.0});
  CHECK(!wrong_data.button.has_value() && !wrong_data.buttons.has_value());
  CHECK(!wrong_data.checked.has_value() && !wrong_data.selected.has_value());
  CHECK(!wrong_data.selected_index.has_value());
  CHECK(wrong_data.files.empty());

  auto guard_target = dom.create_element("div", std::nullopt);
  CHECK(guard_target.has_value());
  page_body.call<void>("appendChild", dom.node_val(*guard_target));
  EventData guard_data;
  CHECK(dom.set_event_listener(
                *guard_target, "ping",
                listening([&](const std::vector<DomNodeId>&, EventData event_data) {
                  guard_data = std::move(event_data);
                }))
            .has_value());
  val guard_target_node = dom.node_val(*guard_target);
  guard_target_node.set("selectedIndex", 1.5);
  val mixed_files = val::object();
  mixed_files.set("length", 4);
  val kept_file = val::object();
  kept_file.set("name", std::string{"kept.txt"});
  val numeric_name_file = val::object();
  numeric_name_file.set("name", 9);
  val last_file = val::object();
  last_file.set("name", std::string{"last.txt"});
  mixed_files.set("0", kept_file);
  mixed_files.set("1", numeric_name_file);
  mixed_files.set("2", std::string{"not-an-object"});
  mixed_files.set("3", last_file);
  guard_target_node.set("files", mixed_files);
  val guarded_event = val::global("Event").new_(std::string{"ping"});
  CHECK(guard_target_node.call<bool>("dispatchEvent", guarded_event));
  CHECK(!guard_data.selected_index.has_value());
  const std::vector<std::string> expected_guarded_names{"kept.txt", "last.txt"};
  CHECK(guard_data.files == expected_guarded_names);

  val out_of_range_event = val::global("Event").new_(std::string{"ping"});
  guard_target_node.set("selectedIndex", 2147483648.0);
  val invalid_length_files = val::object();
  invalid_length_files.set("length", std::string{"2"});
  guard_target_node.set("files", invalid_length_files);
  CHECK(guard_target_node.call<bool>("dispatchEvent", out_of_range_event));
  CHECK(!guard_data.selected_index.has_value());
  CHECK(guard_data.files.empty());

  val fractional_length_event = val::global("Event").new_(std::string{"ping"});
  val fractional_length_files = val::object();
  fractional_length_files.set("length", 2.5);
  val first_fractional_file = val::object();
  first_fractional_file.set("name", std::string{"first.txt"});
  val second_fractional_file = val::object();
  second_fractional_file.set("name", std::string{"second.txt"});
  fractional_length_files.set("0", first_fractional_file);
  fractional_length_files.set("1", second_fractional_file);
  guard_target_node.set("files", fractional_length_files);
  CHECK(guard_target_node.call<bool>("dispatchEvent", fractional_length_event));
  CHECK(guard_data.files.empty());

  val huge_length_event = val::global("Event").new_(std::string{"ping"});
  val sparse_files = val::object();
  sparse_files.set("length", std::numeric_limits<std::uint32_t>::max());
  val first_sparse_file = val::object();
  first_sparse_file.set("name", std::string{"first.txt"});
  val second_sparse_file = val::object();
  second_sparse_file.set("name", std::string{"second.txt"});
  sparse_files.set("0", first_sparse_file);
  sparse_files.set("1", second_sparse_file);
  guard_target_node.set("files", sparse_files);
  CHECK(guard_target_node.call<bool>("dispatchEvent", huge_length_event));
  const std::vector<std::string> expected_sparse_names{"first.txt", "second.txt"};
  CHECK(guard_data.files == expected_sparse_names);

  val capped_length_event = val::global("Event").new_(std::string{"ping"});
  val capped_files = val::object();
  capped_files.set("length", 10001);
  for (int entry_index = 0; entry_index <= 10000; ++entry_index) {
    val capped_entry = val::object();
    capped_entry.set("name", std::string{"file-"} + std::to_string(entry_index) + ".txt");
    capped_files.set(std::to_string(entry_index), capped_entry);
  }
  guard_target_node.set("files", capped_files);
  CHECK(guard_target_node.call<bool>("dispatchEvent", capped_length_event));
  CHECK(guard_data.files.size() == 10000);
  CHECK(guard_data.files.front() == "file-0.txt");
  CHECK(guard_data.files.back() == "file-9999.txt");

  // An absent entry ends the scan even when later indices are
  // present: index 1 is left unset, so only the index-0 name is
  // reported, not the names at indices 2 and 3.
  val hole_length_event = val::global("Event").new_(std::string{"ping"});
  val holed_files = val::object();
  holed_files.set("length", 4);
  val before_hole_file = val::object();
  before_hole_file.set("name", std::string{"before-hole.txt"});
  val after_hole_first_file = val::object();
  after_hole_first_file.set("name", std::string{"after-hole-first.txt"});
  val after_hole_second_file = val::object();
  after_hole_second_file.set("name", std::string{"after-hole-second.txt"});
  holed_files.set("0", before_hole_file);
  holed_files.set("2", after_hole_first_file);
  holed_files.set("3", after_hole_second_file);
  guard_target_node.set("files", holed_files);
  CHECK(guard_target_node.call<bool>("dispatchEvent", hole_length_event));
  const std::vector<std::string> expected_holed_names{"before-hole.txt"};
  CHECK(guard_data.files == expected_holed_names);

  val negative_index_event = val::global("Event").new_(std::string{"ping"});
  guard_target_node.set("selectedIndex", -1);
  val empty_files = val::object();
  empty_files.set("length", 0);
  guard_target_node.set("files", empty_files);
  CHECK(guard_target_node.call<bool>("dispatchEvent", negative_index_event));
  CHECK(guard_data.selected_index == std::optional<int>{-1});
  CHECK(guard_data.files.empty());

  // Location changes: a popstate reaches every live BrowserDom, skips
  // a listener removed during notification and a dom destroyed mid-notify.
  std::int32_t location_changes = 0;
  const LocationListenerId location_listener =
      dom.add_location_listener([&] { ++location_changes; });
  std::int32_t second_dom_changes = 0;
  auto companion_dom = std::make_unique<BrowserDom>();
  companion_dom->add_location_listener([&] { ++second_dom_changes; });
  std::int32_t doomed_changes = 0;
  auto doomed_dom = std::make_unique<BrowserDom>();
  doomed_dom->add_location_listener([&] { ++doomed_changes; });
  const LocationListenerId destroyer_id =
      dom.add_location_listener([&] { doomed_dom.reset(); });
  val popstate_event = val::global("Event").new_(std::string{"popstate"});
  val::global("window").call<bool>("dispatchEvent", popstate_event);
  CHECK(location_changes == 1);
  CHECK(second_dom_changes == 1);
  CHECK(doomed_changes == 0);
  dom.remove_location_listener(destroyer_id);

  std::int32_t removed_changes = 0;
  LocationListenerId removed_id{0};
  const LocationListenerId remover_id = dom.add_location_listener([&] {
    if (removed_id != 0) {
      dom.remove_location_listener(removed_id);
      removed_id = 0;
    }
  });
  removed_id = dom.add_location_listener([&] { ++removed_changes; });
  val second_popstate_event = val::global("Event").new_(std::string{"popstate"});
  val::global("window").call<bool>("dispatchEvent", second_popstate_event);
  CHECK(location_changes == 2);
  CHECK(second_dom_changes == 2);
  CHECK(removed_changes == 0);
  dom.remove_location_listener(remover_id);
  dom.remove_location_listener(location_listener);
  companion_dom.reset();

  std::int32_t self_first_calls = 0;
  std::int32_t self_second_calls = 0;
  auto self_destroying_dom = std::make_unique<BrowserDom>();
  self_destroying_dom->add_location_listener([&] {
    ++self_first_calls;
    self_destroying_dom.reset();
  });
  self_destroying_dom->add_location_listener([&] { ++self_second_calls; });
  std::int32_t survivor_changes = 0;
  auto survivor_dom = std::make_unique<BrowserDom>();
  survivor_dom->add_location_listener([&] { ++survivor_changes; });
  val self_destruct_event = val::global("Event").new_(std::string{"popstate"});
  val::global("window").call<bool>("dispatchEvent", self_destruct_event);
  CHECK(self_first_calls == 1);
  CHECK(self_second_calls == 0);
  CHECK(survivor_changes == 1);
  survivor_dom.reset();

  // value and checked reach the live control, not only its markup.
  auto field = dom.create_element("input", std::nullopt);
  CHECK(field.has_value());
  CHECK(dom.set_attribute(*field, "value", "abc").has_value());
  dom.node_val(*field).set("value", std::string{"typed"});
  CHECK(dom.set_attribute(*field, "value", "").has_value());
  CHECK(dom.node_val(*field)["value"].as<std::string>().empty());
  CHECK(dom.set_boolean_attribute(*field, "checked", true).has_value());
  dom.node_val(*field).set("checked", false);
  CHECK(dom.set_boolean_attribute(*field, "checked", true).has_value());
  CHECK(dom.node_val(*field)["checked"].as<bool>());
  CHECK(dom.set_boolean_attribute(*field, "checked", false).has_value());
  CHECK(!dom.node_val(*field)["checked"].as<bool>());

  // Removing a node that is not there is an error, not a JS throw.
  CHECK(!dom.remove_child(*outer, *field).has_value());

  // EmbindDom.PassiveWheelListenerDoesNotCancelDefault: a passive
  // listener cannot cancel the default, a non-passive one can.
  // dispatchEvent returns false exactly when the default was
  // canceled.
  auto passive_root = dom.create_element("div", std::nullopt);
  auto nonpassive_root = dom.create_element("div", std::nullopt);
  CHECK(passive_root.has_value() && nonpassive_root.has_value());
  int passive_fired = 0;
  int nonpassive_fired = 0;
  CHECK(dom.set_event_listener(
            *passive_root, "wheel",
            [&passive_fired](const std::vector<DomNodeId>&, EventData) {
              ++passive_fired;
              return EventOutcome{.prevents_default = true};
            },
            true)
            .has_value());
  CHECK(dom.set_event_listener(
            *nonpassive_root, "wheel",
            [&nonpassive_fired](const std::vector<DomNodeId>&, EventData) {
              ++nonpassive_fired;
              return EventOutcome{.prevents_default = true};
            },
            false)
            .has_value());
  // The WheelEvent constructor takes an options object; build it
  // with cancelable and bubbles set so preventDefault is in play.
  auto cancelable_wheel = []() {
    val options = val::object();
    options.set("cancelable", true);
    options.set("bubbles", true);
    return val::global("WheelEvent").new_(std::string{"wheel"}, options);
  };
  CHECK(dom.node_val(*passive_root).call<bool>("dispatchEvent", cancelable_wheel()));
  CHECK(passive_fired == 1);
  CHECK(!dom.node_val(*nonpassive_root).call<bool>("dispatchEvent", cancelable_wheel()));
  CHECK(nonpassive_fired == 1);
  CHECK(dom.remove_event_listener(*nonpassive_root, "wheel").has_value());
  CHECK(dom.node_val(*nonpassive_root).call<bool>("dispatchEvent", cancelable_wheel()));
  CHECK(nonpassive_fired == 1);

  // Replacing a listener on the same (node, event type) with a new
  // passive mode applies the new mode: the passive one cannot cancel
  // the default, and its non-passive replacement can, while the old
  // handler stops firing.
  auto replace_root = dom.create_element("div", std::nullopt);
  CHECK(replace_root.has_value());
  page_body.call<void>("appendChild", dom.node_val(*replace_root));
  int replace_calls = 0;
  auto prevent_default = [&replace_calls](const std::vector<DomNodeId>&, EventData) {
    ++replace_calls;
    return EventOutcome{.prevents_default = true};
  };
  CHECK(dom.set_event_listener(*replace_root, "wheel", prevent_default, true).has_value());
  CHECK(dom.node_val(*replace_root).call<bool>("dispatchEvent", cancelable_wheel()));
  CHECK(replace_calls == 1);
  CHECK(dom.set_event_listener(*replace_root, "wheel", prevent_default, false).has_value());
  CHECK(!dom.node_val(*replace_root).call<bool>("dispatchEvent", cancelable_wheel()));
  CHECK(replace_calls == 2);

  // Removing then re-attaching a listener keeps its parked slot:
  // the first attach fires once, the removed listener fires no
  // more, a second removal is a no-op, and the re-attached
  // listener fires exactly once per click.
  auto reattach_root = dom.create_element("div", std::nullopt);
  CHECK(reattach_root.has_value());
  page_body.call<void>("appendChild", dom.node_val(*reattach_root));
  int reattach_calls = 0;
  auto count_reattach = listening([&reattach_calls](const std::vector<DomNodeId>&, EventData) {
    ++reattach_calls;
  });
  CHECK(dom.set_event_listener(*reattach_root, "click", count_reattach).has_value());
  dom.node_val(*reattach_root).call<void>("click");
  CHECK(reattach_calls == 1);
  CHECK(dom.remove_event_listener(*reattach_root, "click").has_value());
  CHECK(dom.remove_event_listener(*reattach_root, "click").has_value());
  dom.node_val(*reattach_root).call<void>("click");
  CHECK(reattach_calls == 1);
  CHECK(dom.set_event_listener(*reattach_root, "click", count_reattach).has_value());
  dom.node_val(*reattach_root).call<void>("click");
  CHECK(reattach_calls == 2);

  publish(failure_.empty() ? "embind_dom_test: PASS" : failure_);
  return failure_.empty() ? 0 : 1;
}
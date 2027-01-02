#include "graft/embind_dom.hpp"

#include <emscripten/html5.h>
#include <emscripten/bind.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "graft/failure_reporter.hpp"
#include "graft/fetch_browser.hpp"

namespace graft {

using emscripten::val;

namespace {
val global() {
  return val::global();
}
val document() {
  return global()["document"];
}
val window() {
  return global()["window"];
}

// Installs the page's single popstate listener. The global guard
// keeps a second BrowserDom from adding another window listener.
void install_popstate_listener() {
  EM_ASM({
    if (!globalThis["__graft_popstate_listener_installed"]) {
      globalThis["__graft_popstate_listener_installed"] = true;
      window.addEventListener("popstate", function() {
        Module._graft_notify_location_changed();
      });
    }
  });
}

// Inputs, text areas and selects keep what the user sees in a
// property that stops following the attribute once they are used.
void write_control_state(val& element, std::string_view property_name, const val& state) {
  const val local_name = element["localName"];
  if (local_name.isUndefined() || local_name.isNull()) {
    return;
  }
  const std::string tag_name = local_name.as<std::string>();
  const bool holds_value =
      tag_name == "input" || tag_name == "textarea" || tag_name == "select";
  // A file input only lets script clear it.
  if ((property_name == "value" && holds_value &&
       !(tag_name == "input" && element["type"].as<std::string>() == "file")) ||
      (property_name == "checked" && tag_name == "input")) {
    element.set(std::string{property_name}, state);
  }
}

std::optional<std::string> read_string_property(const val& object,
                                               std::string_view property_name) {
  const val property = object[std::string{property_name}];
  if (!property.isString()) {
    return std::nullopt;
  }
  return property.as<std::string>();
}

std::optional<bool> read_optional_boolean_property(const val& object,
                                                   std::string_view property_name) {
  const val property = object[std::string{property_name}];
  if (property.isTrue()) {
    return true;
  }
  if (property.isFalse()) {
    return false;
  }
  return std::nullopt;
}

bool read_boolean_property(const val& object, std::string_view property_name) {
  const auto property = read_optional_boolean_property(object, property_name);
  return property.value_or(false);
}

std::optional<double> read_finite_number_property(const val& object,
                                                  std::string_view property_name) {
  const val property = object[std::string{property_name}];
  if (!property.isNumber()) {
    return std::nullopt;
  }
  const double number = property.as<double>();
  if (!std::isfinite(number)) {
    return std::nullopt;
  }
  return number;
}

std::optional<double> read_whole_number_property(const val& object,
                                                 std::string_view property_name) {
  const auto number = read_finite_number_property(object, property_name);
  if (!number || std::trunc(*number) != *number) {
    return std::nullopt;
  }
  return number;
}

std::optional<int> read_integer_property(const val& object, std::string_view property_name) {
  const auto number = read_whole_number_property(object, property_name);
  if (!number) {
    return std::nullopt;
  }
  const double minimum = static_cast<double>(std::numeric_limits<int>::min());
  const double maximum = static_cast<double>(std::numeric_limits<int>::max());
  if (*number < minimum || *number > maximum) {
    return std::nullopt;
  }
  return static_cast<int>(*number);
}

std::optional<std::uint32_t> read_unsigned_property(const val& object,
                                                    std::string_view property_name) {
  const auto number = read_whole_number_property(object, property_name);
  if (!number) {
    return std::nullopt;
  }
  const double maximum = static_cast<double>(std::numeric_limits<std::uint32_t>::max());
  if (*number < 0.0 || *number > maximum) {
    return std::nullopt;
  }
  return static_cast<std::uint32_t>(*number);
}

bool is_javascript_object(const val& value) {
  return !value.isNull() && value.typeOf().as<std::string>() == "object";
}

bool has_live_handler(const val& handler) {
  return !handler.isUndefined() && !handler.isNull();
}

// A declared file-list length is untrusted: scan at most this many
// entries even when the length claims more.
constexpr std::uint32_t MAX_FILE_LIST_ENTRIES = 10000;

std::vector<std::string> read_file_names(const val& target) {
  const val files = target["files"];
  if (!is_javascript_object(files)) {
    return {};
  }
  const auto length = read_unsigned_property(files, "length");
  if (!length) {
    return {};
  }
  const std::uint32_t scan_limit = std::min<std::uint32_t>(*length, MAX_FILE_LIST_ENTRIES);
  std::vector<std::string> file_names;
  for (std::uint32_t index = 0; index < scan_limit; ++index) {
    const val entry = files[index];
    // An absent entry ends the list: later indices are not probed.
    if (entry.isUndefined()) {
      break;
    }
    if (!is_javascript_object(entry)) {
      continue;
    }
    const auto name = read_string_property(entry, "name");
    if (!name) {
      continue;
    }
    file_names.push_back(*name);
  }
  return file_names;
}

EventData read_event_data(const val& event, const val& target) {
  EventData event_data;
  // Only a text value counts: a list item's `value`, for one, is a
  // number.
  event_data.target_value = read_string_property(target, "value");
  event_data.key = read_string_property(event, "key");
  event_data.code = read_string_property(event, "code");
  event_data.repeat = read_boolean_property(event, "repeat");
  event_data.ctrl_pressed = read_boolean_property(event, "ctrlKey");
  event_data.shift_pressed = read_boolean_property(event, "shiftKey");
  event_data.alt_pressed = read_boolean_property(event, "altKey");
  event_data.meta_pressed = read_boolean_property(event, "metaKey");
  event_data.client_x = read_finite_number_property(event, "clientX");
  event_data.client_y = read_finite_number_property(event, "clientY");
  event_data.page_x = read_finite_number_property(event, "pageX");
  event_data.page_y = read_finite_number_property(event, "pageY");
  event_data.button = read_integer_property(event, "button");
  event_data.buttons = read_unsigned_property(event, "buttons");
  event_data.checked = read_optional_boolean_property(target, "checked");
  event_data.selected = read_optional_boolean_property(target, "selected");
  event_data.selected_index = read_integer_property(target, "selectedIndex");
  event_data.files = read_file_names(target);
  return event_data;
}
}  // namespace

// The JS-event listener bodies, indexed by the id handed to the
// EM_ASM-built JS function. embind's val(functor) returns a val with
// an already-invalid handle in this Emscripten version, so the JS
// side is built by hand and calls back through the exported
// graft_fire_listener trampoline instead.
struct ListenerEntry {
  std::function<void(const emscripten::val& event)> body;
};

std::vector<ListenerEntry>& listener_table() {
  static std::vector<ListenerEntry> table;
  return table;
}

// Every BrowserDom currently alive on the page, so one popstate
// handler can notify all of them.
std::vector<BrowserDom*>& live_browser_doms() {
  static std::vector<BrowserDom*> live_doms;
  return live_doms;
}

// Called from the EM_ASM-built JS function with the listener id and
// the event's embind handle. Rebuilds the event val and dispatches.
extern "C" {
EMSCRIPTEN_KEEPALIVE
void graft_fire_listener(std::int32_t listener_id, std::int32_t event_handle) {
  auto& table = graft::listener_table();
  if (listener_id < 0 || static_cast<std::size_t>(listener_id) >= table.size()) {
    return;
  }
  emscripten::val event = emscripten::val::take_ownership(
      reinterpret_cast<emscripten::EM_VAL>(static_cast<uintptr_t>(event_handle)));
  // A copy: the handlers may register listeners, which moves the table.
  const auto body = table[static_cast<std::size_t>(listener_id)].body;
  graft::run_or_abort([&body, &event] { body(event); });
}
}

// Called from the page's popstate listener. Snapshots the live doms
// first, then notifies each one still alive.
extern "C" {
EMSCRIPTEN_KEEPALIVE
void graft_notify_location_changed() {
  const std::vector<graft::BrowserDom*> snapshot_doms = graft::live_browser_doms();
  graft::run_or_abort([&snapshot_doms] {
    for (graft::BrowserDom* dom : snapshot_doms) {
      const auto& live_doms = graft::live_browser_doms();
      if (std::ranges::find(live_doms, dom) == live_doms.end()) {
        continue;
      }
      dom->notify_location_changed();
    }
  });
}
}

BrowserDom::BrowserDom() {
  live_browser_doms().push_back(this);
  install_browser_fetch();
}

BrowserDom::~BrowserDom() {
  std::erase(live_browser_doms(), this);
}

LocationListenerId BrowserDom::add_location_listener(LocationListener listener) {
  const bool had_no_listeners = location_listeners_.empty();
  const LocationListenerId listener_id = location_listeners_.add(std::move(listener));
  if (had_no_listeners) {
    install_popstate_listener();
  }
  return listener_id;
}

void BrowserDom::remove_location_listener(LocationListenerId listener_id) {
  location_listeners_.remove(listener_id);
}

void BrowserDom::notify_location_changed() {
  location_listeners_.notify();
}

std::string BrowserDom::next_identity_attribute() {
  static std::uint32_t dom_count{0};
  return "data-graft-id-" + std::to_string(++dom_count);
}

std::expected<DomNodeId, DomError> BrowserDom::create_element(
    std::string_view tag_name, std::optional<std::string_view> namespace_uri) {
  val owner_document = document();
  val element = namespace_uri
                    ? owner_document.call<val>("createElementNS", std::string{*namespace_uri},
                                    std::string{tag_name})
                    : owner_document.call<val>("createElement", std::string{tag_name});
  if (element.isUndefined() || element.isNull()) {
    return std::unexpected(DomError{DomErrorKind::NodeNotFound, "createElement failed"});
  }
  return register_node(std::move(element));
}

std::expected<DomNodeId, DomError> BrowserDom::create_text(std::string_view text_content) {
  val node = document().call<val>("createTextNode", std::string{text_content});
  return register_node(std::move(node));
}

std::expected<emscripten::val, DomError> BrowserDom::node(DomNodeId id) const {
  if (id.value >= registry_.size()) {
    return std::unexpected(DomError{DomErrorKind::NodeNotFound, "unknown node id"});
  }
  return registry_[id.value];
}

void BrowserDom::detach_listener(const emscripten::val& target, const std::string& event_name,
                                 const emscripten::val& handler) {
  if (has_live_handler(handler)) {
    target.call<void>("removeEventListener", event_name, handler, true);
  }
}

DomNodeId BrowserDom::register_node(emscripten::val node) const {
  registry_.push_back(std::move(node));
  return DomNodeId{static_cast<std::uint64_t>(registry_.size() - 1)};
}

std::expected<void, DomError> BrowserDom::set_attribute(DomNodeId node_id,
                                                         std::string_view attribute_name,
                                                         std::string_view attribute_value) {
  auto target = node(node_id);
  if (!target) return std::unexpected(target.error());
  target->call<void>("setAttribute", std::string{attribute_name}, std::string{attribute_value});
  write_control_state(*target, attribute_name,
                      attribute_name == "checked" ? val(true)
                                                  : val(std::string{attribute_value}));
  return {};
}

std::expected<void, DomError> BrowserDom::set_boolean_attribute(
    DomNodeId node_id, std::string_view attribute_name, bool present) {
  auto target = node(node_id);
  if (!target) return std::unexpected(target.error());
  if (present) {
    target->call<void>("setAttribute", std::string{attribute_name}, std::string{});
  } else {
    target->call<void>("removeAttribute", std::string{attribute_name});
  }
  if (attribute_name == "checked") {
    write_control_state(*target, attribute_name, val(present));
  } else if (attribute_name == "value") {
    write_control_state(*target, attribute_name, val(std::string{}));
  }
  return {};
}

std::expected<void, DomError> BrowserDom::append_child(DomNodeId parent_id, DomNodeId child_id) {
  auto parent = node(parent_id);
  auto child = node(child_id);
  if (!parent) return std::unexpected(parent.error());
  if (!child) return std::unexpected(child.error());
  parent->call<void>("appendChild", *child);
  return {};
}

std::expected<void, DomError> BrowserDom::insert_child(DomNodeId parent_id, DomNodeId child_id,
                                                        std::optional<DomNodeId> sibling) {
  auto parent = node(parent_id);
  auto child = node(child_id);
  if (!parent) return std::unexpected(parent.error());
  if (!child) return std::unexpected(child.error());
  if (sibling) {
    auto sibling_node = node(*sibling);
    if (!sibling_node) return std::unexpected(sibling_node.error());
    parent->call<void>("insertBefore", *child, *sibling_node);
  } else {
    parent->call<void>("appendChild", *child);
  }
  return {};
}

std::expected<std::vector<DomChild>, DomError> BrowserDom::child_nodes(
    DomNodeId parent_id) const {
  auto parent = node(parent_id);
  if (!parent) return std::unexpected(parent.error());
  constexpr int element_node_type = 1;
  constexpr int text_node_type = 3;
  constexpr int comment_node_type = 8;
  val child_list = (*parent)["childNodes"];
  const unsigned child_count = child_list["length"].as<unsigned>();
  std::vector<DomChild> children;
  children.reserve(child_count);
  for (unsigned index = 0; index < child_count; ++index) {
    val child = child_list[index];
    const int node_type = child["nodeType"].as<int>();
    if (node_type != element_node_type && node_type != text_node_type &&
        node_type != comment_node_type) {
      continue;
    }
    DomChild described{.id = register_node(child)};
    if (node_type == element_node_type) {
      described.kind = DomChildKind::Element;
      described.tag_name = child["localName"].as<std::string>();
    } else {
      described.kind = node_type == text_node_type ? DomChildKind::Text : DomChildKind::Comment;
      described.text_content = child["data"].as<std::string>();
    }
    children.push_back(std::move(described));
  }
  return children;
}

std::expected<void, DomError> BrowserDom::remove_child(DomNodeId parent_id, DomNodeId child_id) {
  auto parent = node(parent_id);
  auto child = node(child_id);
  if (!parent) return std::unexpected(parent.error());
  if (!child) return std::unexpected(child.error());
  // Asking the dom to remove a node that is not there throws.
  if (!(*child)["parentNode"].strictlyEquals(*parent)) {
    return std::unexpected(
        DomError{DomErrorKind::ChildRemovalFailed, "node is not a child of the parent"});
  }
  parent->call<void>("removeChild", *child);
  return {};
}

std::expected<std::optional<std::string>, DomError> BrowserDom::get_attribute(
    DomNodeId node_id, std::string_view attribute_name) const {
  auto target = node(node_id);
  if (!target) return std::unexpected(target.error());
  val result = target->call<val>("getAttribute", std::string{attribute_name});
  if (result.isNull() || result.isUndefined()) {
    return std::nullopt;
  }
  return std::optional<std::string>{result.as<std::string>()};
}

std::expected<void, DomError> BrowserDom::push_history(std::string_view url) {
  window()["history"].call<void>("pushState", val::null(), std::string{url}, std::string{url});
  return {};
}

std::expected<void, DomError> BrowserDom::replace_history(std::string_view url) {
  window()["history"].call<void>("replaceState", val::null(), std::string{url},
                                 std::string{url});
  return {};
}

void BrowserDom::go_history(int steps) {
  window()["history"].call<void>("go", emscripten::val(steps));
}

std::expected<std::string, DomError> BrowserDom::current_url() const {
  val location = window()["location"];
  std::string path = location["pathname"].as<std::string>();
  std::string search = location["search"].as<std::string>();
  if (!search.empty() && search != "null") {
    path += search;
  }
  return path;
}

emscripten::val BrowserDom::body() const {
  return document()["body"];
}

std::expected<DomNodeId, DomError> BrowserDom::body_id() {
  val body_element = body();
  if (body_element.isUndefined() || body_element.isNull()) {
    return std::unexpected(DomError{DomErrorKind::NodeNotFound, "document.body is missing"});
  }
  return register_node(std::move(body_element));
}

std::expected<DomNodeId, DomError> BrowserDom::find_element_by_id(std::string_view element_id) {
  val found = document().call<val>("getElementById", std::string{element_id});
  if (found.isUndefined() || found.isNull()) {
    return std::unexpected(DomError{DomErrorKind::NodeNotFound,
                                    "no element with id " + std::string{element_id}});
  }
  return register_node(std::move(found));
}

emscripten::val BrowserDom::node_val(DomNodeId id) const {
  auto target = node(id);
  if (!target) return val::null();
  return *target;
}

std::expected<std::optional<NodeIdentity>, DomError> BrowserDom::node_identity(
    DomNodeId node_id) const {
  auto target = node(node_id);
  if (!target) return std::unexpected(target.error());
  // Park the registry index on the element itself: the listener body
  // reads it back when the event arrives, so the target lookup is a
  // property read instead of a registry scan.
  target->call<void>("setAttribute", identity_attribute_name_, std::to_string(node_id.value));
  return std::optional<NodeIdentity>{NodeIdentity{node_id.value}};
}

std::expected<void, DomError> BrowserDom::set_event_listener(DomNodeId node_id,
                                                             std::string_view event_name,
                                                             DomEventListener listener,
                                                             bool passive) {
  auto target = node(node_id);
  if (!target) return std::unexpected(target.error());

  const std::string event_name_str{event_name};
  auto& attached = attached_listeners_[node_id][event_name_str];

  // Replacement: detach the previous JS handler before parking a
  // new one, mirroring the Dom contract that set_event_listener
  // replaces any listener already attached for the type.
  detach_listener(*target, event_name_str, attached.handler);

  // The listener is told every node from the event target upwards
  // that carries one of this dom's identities (the attribute holds
  // the registry index), so no registry scan is needed.
  std::function<void(const val& event)> body = [listener,
                                                attribute_name = identity_attribute_name_](
                                                   const val& event) {
    std::vector<DomNodeId> stamped_lineage;
    // An event that does not bubble belongs to its target alone.
    const bool bubbles = event["bubbles"].as<bool>();
    const val target = event["target"];
    val element = target;
    while (!element.isUndefined() && !element.isNull()) {
      val identity_attribute =
          element.call<val>("getAttribute", attribute_name);
      if (!identity_attribute.isUndefined() && !identity_attribute.isNull()) {
        // Markup the runtime did not write may carry anything here.
        const std::string text = identity_attribute.as<std::string>();
        const char* const text_end = text.data() + text.size();
        std::uint64_t identity{};
        const auto parsed = std::from_chars(text.data(), text_end, identity);
        if (parsed.ec == std::errc{} && parsed.ptr == text_end) {
          stamped_lineage.push_back(DomNodeId{identity});
        }
      }
      element = bubbles ? element["parentElement"] : val::null();
    }
    EventData event_data = read_event_data(event, target);
    const EventOutcome outcome = listener(stamped_lineage, std::move(event_data));
    if (outcome.prevents_default) {
      event.call<void>("preventDefault");
    }
    if (outcome.stops_propagation) {
      event.call<void>("stopPropagation");
    }
  };

  // Reuse the previous slot so the parked JS function name stays
  // stable across replacements; the table entry is overwritten in
  // place. A fresh slot is allocated only when there is no parked
  // slot yet (first attach); removal keeps the entry, so a later
  // attach reuses it. The table is shared by every dom, so its size
  // numbers them.
  auto& table = listener_table();
  std::int32_t slot;
  if (attached.slot >= 0 && static_cast<std::size_t>(attached.slot) < table.size()) {
    slot = attached.slot;
    table[static_cast<std::size_t>(slot)] = ListenerEntry{std::move(body)};
  } else {
    slot = static_cast<std::int32_t>(table.size());
    table.push_back(ListenerEntry{std::move(body)});
    attached.slot = slot;
  }

  // The JS function calls back into the exported trampoline with the
  // listener id and the event's embind handle. EM_ASM returns 0 for
  // a function, so the handle comes back through globalThis keyed by
  // the listener id — one parked function per listener, so every
  // element gets its own handler.
  EM_ASM({
    const fire = Module._graft_fire_listener;
    const slot = arguments[0];
    globalThis["__graft_listener_fn_" + slot] = function(event) {
      fire(slot, Emval.toHandle(event));
    };
  }, slot);
  const std::string parked_name = "__graft_listener_fn_" + std::to_string(slot);
  val handler = val::global(parked_name.c_str());
  attached.handler = handler;
  // The handle is all that needs the function from here on.
  global().delete_(parked_name);
  emscripten::val options = emscripten::val::global("Object").new_();
  options.set("capture", true);
  options.set("passive", passive);
  target->call<void>("addEventListener", event_name_str, handler, options);
  return {};
}

std::expected<void, DomError> BrowserDom::remove_event_listener(DomNodeId node_id,
                                                                std::string_view event_name) {
  auto target = node(node_id);
  if (!target) return std::unexpected(target.error());

  const std::string event_name_str{event_name};
  const auto node_iterator = attached_listeners_.find(node_id);
  if (node_iterator == attached_listeners_.end()) {
    return {};
  }
  const auto listener_iterator = node_iterator->second.find(event_name_str);
  if (listener_iterator == node_iterator->second.end()) {
    return {};
  }
  AttachedListener& attached = listener_iterator->second;
  // A second removal finds no live handler: a no-op, not a
  // re-detach of a handler that is already gone.
  if (!has_live_handler(attached.handler)) {
    return {};
  }
  detach_listener(*target, event_name_str, attached.handler);
  // Keep the entry and its parked slot, clearing only the handler,
  // so a later attach reuses the slot instead of growing the table.
  attached.handler = val::null();
  return {};
}

}  // namespace graft
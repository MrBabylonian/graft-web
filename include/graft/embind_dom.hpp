#pragma once

#include <emscripten/bind.h>
#include <emscripten/emscripten.h>
#include <emscripten/val.h>

#include <map>
#include <string>
#include <vector>

#include "graft/dom.hpp"

namespace graft {

// Browser Dom implementation. Holds JS values through val's
// reference counting; DomNodeId values index into a registry of
// live val handles so the reconciler can pass opaque IDs.
class BrowserDom final : public Dom {
 public:
  BrowserDom();
  ~BrowserDom() override;
  // The live-dom registry keys instances by address, so moving or
  // copying one would leave stale entries.
  BrowserDom(const BrowserDom&) = delete;
  BrowserDom& operator=(const BrowserDom&) = delete;
  BrowserDom(BrowserDom&&) = delete;
  BrowserDom& operator=(BrowserDom&&) = delete;

  std::expected<DomNodeId, DomError> create_element(
      std::string_view tag_name, std::optional<std::string_view> namespace_uri) override;

  std::expected<DomNodeId, DomError> create_text(std::string_view text_content) override;

  std::expected<void, DomError> set_attribute(DomNodeId node_id,
                                                std::string_view attribute_name,
                                                std::string_view attribute_value) override;

  std::expected<void, DomError> set_boolean_attribute(
      DomNodeId node_id, std::string_view attribute_name, bool present) override;

  std::expected<void, DomError> append_child(DomNodeId parent_id, DomNodeId child_id) override;

  std::expected<void, DomError> insert_child(DomNodeId parent_id, DomNodeId child_id,
                                               std::optional<DomNodeId> sibling) override;

  std::expected<void, DomError> remove_child(DomNodeId parent_id, DomNodeId child_id) override;

  std::expected<std::optional<std::string>, DomError> get_attribute(
      DomNodeId node_id, std::string_view attribute_name) const override;

  std::expected<std::optional<NodeIdentity>, DomError> node_identity(
      DomNodeId node_id) const override;

  // Reports the element, text and comment children of the parent, in
  // document order. Children the runtime did not create (markup
  // that was already in the page) are registered on the way, so
  // the ids it returns are usable like any other node id.
  std::expected<std::vector<DomChild>, DomError> child_nodes(DomNodeId parent_id) const override;

  std::expected<void, DomError> push_history(std::string_view url) override;

  std::expected<void, DomError> replace_history(std::string_view url) override;

  void go_history(int steps) override;

  std::expected<std::string, DomError> current_url() const override;

  LocationListenerId add_location_listener(LocationListener listener) override;

  void remove_location_listener(LocationListenerId listener_id) override;

  void notify_location_changed() override;

  std::expected<void, DomError> set_event_listener(DomNodeId node_id, std::string_view event_name,
                                                   DomEventListener listener,
                                                   bool passive = false) override;

  std::expected<void, DomError> remove_event_listener(DomNodeId node_id,
                                                      std::string_view event_name) override;

  // The <body> element, for mounting the render root.
  emscripten::val body() const;

  // The <body> element registered in the node registry, so it can
  // serve as a parent for append_child / RenderRoot mounting.
  std::expected<DomNodeId, DomError> body_id();

  // The element of the live document with the given id, registered
  // so it can serve as a mount or hydration host. Fails when the
  // document has no such element.
  std::expected<DomNodeId, DomError> find_element_by_id(std::string_view element_id);

  // The raw JS object behind a registered node id, for tests and
  // hosts that need to attach the registry's nodes to the document.
  emscripten::val node_val(DomNodeId id) const;

 private:
  // Numbers the doms of a page, so that nested apps do not read each
  // other's identities.
  [[nodiscard]] static std::string next_identity_attribute();

  // The attribute this dom parks a node's registry index in.
  std::string identity_attribute_name_{next_identity_attribute()};

  std::expected<emscripten::val, DomError> node(DomNodeId id) const;
  DomNodeId register_node(emscripten::val node) const;

  // Detaches the live JS handler for one event type from target,
  // when one is attached.
  static void detach_listener(const emscripten::val& target, const std::string& event_name,
                              const emscripten::val& handler);

  mutable std::vector<emscripten::val> registry_;

  // Live capture listeners per node, keyed by event name. Tracks the
  // JS handler and the parked slot id so a replacement can detach
  // the previous handler and reuse its existing slot. Removal keeps
  // the entry and clears the handler, so a later attach reuses the
  // slot instead of growing the parked table.
  struct AttachedListener {
    emscripten::val handler;
    // Negative until the first attach allocates one; a map entry is
    // created value-initialised, and zero is a real slot.
    std::int32_t slot{-1};
  };
  std::map<DomNodeId, std::map<std::string, AttachedListener>> attached_listeners_;

  // Location subscriptions.
  LocationListenerRegistry location_listeners_;
};

}  // namespace graft
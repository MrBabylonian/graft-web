#include "graft/worker_browser.hpp"

#include <emscripten/emscripten.h>
#include <emscripten/val.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <typeindex>
#include <utility>
#include <vector>

namespace graft {

namespace {

std::function<void(Envelope)>& worker_dispatch() {
  static std::function<void(Envelope)> dispatch;
  return dispatch;
}

std::vector<std::string>& worker_wrapper_urls() {
  static std::vector<std::string> wrapper_urls;
  return wrapper_urls;
}

BrowserWorkerSlot* find_worker_slot(std::int32_t slot_index) {
  if (slot_index < 0) {
    return nullptr;
  }
  std::vector<BrowserWorkerSlot>& slots = worker_slots();
  const std::size_t index = static_cast<std::size_t>(slot_index);
  if (index >= slots.size()) {
    return nullptr;
  }
  return &slots[index];
}

BrowserWorkerSlot* find_worker_slot(std::size_t slot_index) {
  if (slot_index > static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max())) {
    return nullptr;
  }
  return find_worker_slot(static_cast<std::int32_t>(slot_index));
}

void revoke_worker_wrapper_url(std::size_t slot_index) {
  std::vector<std::string>& wrapper_urls = worker_wrapper_urls();
  if (slot_index >= wrapper_urls.size()) {
    return;
  }
  const std::string wrapper_url = std::exchange(wrapper_urls[slot_index], std::string{});
  if (!wrapper_url.empty()) {
    emscripten::val::global()["URL"].call<void>("revokeObjectURL", emscripten::val(wrapper_url));
  }
}

bool is_javascript_object(const emscripten::val& value) {
  return !value.isNull() && !value.isUndefined() &&
         value.typeOf().as<std::string>() == "object";
}

bool is_javascript_number(const emscripten::val& value) {
  return value.isNumber();
}

std::optional<Envelope> decode_worker_envelope(const emscripten::val& value) {
  if (!is_javascript_object(value)) {
    return std::nullopt;
  }
  const emscripten::val payload = value["payload"];
  const emscripten::val variant_index = value["variantIndex"];
  const emscripten::val connection_id = value["connectionId"];
  const emscripten::val client_id = value["clientId"];
  if (!payload.isString() || !is_javascript_number(variant_index) ||
      !is_javascript_number(connection_id) || !is_javascript_number(client_id)) {
    return std::nullopt;
  }
  return Envelope{static_cast<std::size_t>(variant_index.as<int>()),
                  payload.as<std::string>(),
                  static_cast<std::uint64_t>(connection_id.as<int>()),
                  static_cast<std::uint64_t>(client_id.as<int>())};
}

}  // namespace

std::vector<BrowserWorkerSlot>& worker_slots() {
  static std::vector<BrowserWorkerSlot> slots;
  return slots;
}

emscripten::val worker_message_object(const Envelope& envelope) {
  emscripten::val message = emscripten::val::object();
  message.set("payload", emscripten::val(envelope.payload));
  message.set("variantIndex", static_cast<int>(envelope.variant_index));
  message.set("connectionId", static_cast<int>(envelope.connection_id));
  message.set("clientId", static_cast<int>(envelope.client_id));
  return message;
}

BrowserWorkerTransport::BrowserWorkerTransport(std::map<std::type_index, std::string> worker_urls)
    : worker_urls_(std::move(worker_urls)) {}

void BrowserWorkerTransport::register_worker_module(std::type_index service_type,
                                                    std::string worker_url) {
  worker_urls_[service_type] = std::move(worker_url);
}

std::unique_ptr<WorkerConnection> BrowserWorkerTransport::spawn(
    std::type_index service_type, WorkerSharing, std::function<void(Envelope output)> on_output) {
  const auto url_entry = worker_urls_.find(service_type);
  if (url_entry == worker_urls_.end() || !url_entry->second.starts_with('/')) {
    return nullptr;
  }
  using emscripten::val;
  const std::string origin = val::global()["location"]["origin"].as<std::string>();
  const std::size_t slot_index = worker_slots().size();
  BrowserWorkerSlot new_slot;
  new_slot.sink = std::move(on_output);
  worker_slots().push_back(std::move(new_slot));
  BrowserWorkerSlot& slot = worker_slots()[slot_index];

  const std::string wrapper_script =
      "import createModule from '" + origin + url_entry->second +
      "';\n"
      "globalThis.__graftWorkerModule = await createModule({});\n"
      "self.postMessage({ ready: true });\n";
  val blob_options = val::object();
  blob_options.set("type", "text/javascript");
  val blob_parts = val::array();
  blob_parts.call<void>("push", val(wrapper_script));
  val blob = val::global()["Blob"].new_(blob_parts, blob_options);
  val wrapper_url = val::global()["URL"].call<val>("createObjectURL", blob);
  worker_wrapper_urls().push_back(wrapper_url.as<std::string>());
  val worker_options = val::object();
  worker_options.set("type", "module");
  slot.worker = val::global()["Worker"].new_(wrapper_url, worker_options);

  EM_ASM({
    const slot = arguments[0];
    globalThis["__graft_worker_fn_" + slot] = function(event) {
      var data = event.data;
      if (data && data.ready) { Module._graft_worker_ready(slot); return; }
      Module._graft_worker_output(slot, Emval.toHandle(event.data));
    };
  }, static_cast<int>(slot_index));
  const std::string parked_name = "__graft_worker_fn_" + std::to_string(slot_index);
  slot.handler = val::global(parked_name.c_str());
  val::global().delete_(parked_name);
  slot.worker.call<void>("addEventListener", std::string{"message"}, slot.handler);

  return std::make_unique<BrowserWorkerConnection>(
      std::make_unique<BrowserWorkerControl>(BrowserWorkerControl{slot_index}));
}

BrowserWorkerConnection::BrowserWorkerConnection(std::unique_ptr<BrowserWorkerControl> control)
    : control_(std::move(control)) {
  const std::size_t slot_index =
      control_ ? control_->slot_index : std::numeric_limits<std::size_t>::max();
  send = [slot_index](Envelope envelope) {
    BrowserWorkerSlot* matched_slot = find_worker_slot(slot_index);
    if (matched_slot == nullptr) {
      return;
    }
    BrowserWorkerSlot& slot = *matched_slot;
    if (slot.terminated) {
      return;
    }
    if (!slot.ready) {
      slot.pending.push_back(std::move(envelope));
      return;
    }
    slot.worker.call<void>("postMessage", worker_message_object(envelope));
  };
}

BrowserWorkerConnection::~BrowserWorkerConnection() {
  if (!control_) {
    return;
  }
  BrowserWorkerSlot* matched_slot = find_worker_slot(control_->slot_index);
  if (matched_slot == nullptr) {
    return;
  }
  BrowserWorkerSlot& slot = *matched_slot;
  if (slot.terminated) {
    return;
  }
  slot.terminated = true;
  slot.sink = nullptr;
  std::vector<Envelope>{}.swap(slot.pending);
  slot.worker.call<void>("removeEventListener", std::string{"message"}, slot.handler);
  slot.worker.call<void>("terminate");
  slot.handler = emscripten::val();
  slot.worker = emscripten::val();
  revoke_worker_wrapper_url(control_->slot_index);
}

namespace detail {

void set_worker_dispatch(std::function<void(Envelope)> dispatch) {
  worker_dispatch() = std::move(dispatch);
}

void install_worker_message_handler() {
  EM_ASM({
    self.onmessage = function(event) {
      Module._graft_worker_message(Emval.toHandle(event.data));
    };
  });
}

void install_worker_main_loop_once() {
  static bool installed = false;
  if (installed) {
    return;
  }
  installed = true;
  emscripten_set_main_loop([]() {}, 0, 1);
}

}  // namespace detail

extern "C" {

EMSCRIPTEN_KEEPALIVE
void graft_worker_ready(std::int32_t slot_index) {
  BrowserWorkerSlot* matched_slot = find_worker_slot(slot_index);
  if (matched_slot == nullptr) {
    return;
  }
  BrowserWorkerSlot& slot = *matched_slot;
  if (slot.terminated || slot.ready) {
    return;
  }
  slot.ready = true;
  for (const Envelope& envelope : slot.pending) {
    slot.worker.call<void>("postMessage", worker_message_object(envelope));
  }
  std::vector<Envelope>{}.swap(slot.pending);
  revoke_worker_wrapper_url(static_cast<std::size_t>(slot_index));
}

EMSCRIPTEN_KEEPALIVE
void graft_worker_output(std::int32_t slot_index, std::int32_t data_handle) {
  const emscripten::val value = emscripten::val::take_ownership(
      reinterpret_cast<emscripten::EM_VAL>(static_cast<std::uintptr_t>(data_handle)));
  BrowserWorkerSlot* matched_slot = find_worker_slot(slot_index);
  if (matched_slot == nullptr) {
    return;
  }
  BrowserWorkerSlot& slot = *matched_slot;
  if (slot.terminated) {
    return;
  }
  auto envelope = decode_worker_envelope(value);
  if (!envelope) {
    return;
  }
  const std::function<void(Envelope)> sink = slot.sink;
  if (sink) {
    sink(std::move(*envelope));
  }
}

EMSCRIPTEN_KEEPALIVE
void graft_worker_message(std::int32_t data_handle) {
  const emscripten::val value = emscripten::val::take_ownership(
      reinterpret_cast<emscripten::EM_VAL>(static_cast<std::uintptr_t>(data_handle)));
  auto envelope = decode_worker_envelope(value);
  if (!envelope) {
    return;
  }
  const std::function<void(Envelope)>& dispatch = worker_dispatch();
  if (dispatch) {
    dispatch(std::move(*envelope));
  }
}

}  // extern "C"

}  // namespace graft

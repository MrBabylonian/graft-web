#pragma once

#include <concepts>
#include <cstddef>
#include <emscripten/val.h>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <typeindex>
#include <vector>

#include "graft/transport.hpp"
#include "graft/worker_host.hpp"

namespace graft {

// Browser worker transport: spawns real Web Workers running a registered
// worker module (built with graft_add_worker_module) and routes their
// messages through a per-process slot table.
class BrowserWorkerTransport : public WorkerTransport {
 public:
  explicit BrowserWorkerTransport(std::map<std::type_index, std::string> worker_urls);
  void register_worker_module(std::type_index service_type, std::string worker_url);
  std::unique_ptr<WorkerConnection> spawn(std::type_index service_type, WorkerSharing sharing,
                                          std::function<void(Envelope output)> on_output) override;

 private:
  std::map<std::type_index, std::string> worker_urls_;
};

// Returned by BrowserWorkerTransport::spawn; the single full definition
// with its control block is below. The destructor terminates the Worker.
class BrowserWorkerConnection;

// One spawned Worker and the client-to-worker queue it flushes on ready.
// Slots live in a process-wide vector and are never erased; a connection
// stores only its integer slot index, never a pointer into the table.
struct BrowserWorkerSlot {
  std::function<void(Envelope)> sink;
  emscripten::val worker;   // the one Worker created by spawn; sole owner
  emscripten::val handler;  // the parked JS message listener
  bool ready{false};
  bool terminated{false};
  std::vector<Envelope> pending;  // client-to-worker Envelopes, in send order
};

std::vector<BrowserWorkerSlot>& worker_slots();

// Builds { payload, variantIndex, connectionId, clientId } (ids as int).
emscripten::val worker_message_object(const Envelope& envelope);

struct BrowserWorkerControl { std::size_t slot_index; };  // owned by the connection

class BrowserWorkerConnection final : public WorkerConnection {
 public:
  explicit BrowserWorkerConnection(std::unique_ptr<BrowserWorkerControl> control);
  ~BrowserWorkerConnection() override;  // termination
 private:
  std::unique_ptr<BrowserWorkerControl> control_;
};

namespace detail {
void set_worker_dispatch(std::function<void(Envelope)> dispatch);
void install_worker_message_handler();
void install_worker_main_loop_once();
}  // namespace detail

// Worker module entry point: builds the WorkerHost for Service, posts its
// outputs to the main thread and installs self.onmessage for inbound
// envelopes. Call it from main() in a wasm worker module.
template <typename Service, typename... MessageTypes>
  requires std::default_initializable<Service> && (MessageCodec<MessageTypes> && ...)
void run_worker_service() {
  auto push_output = [](Envelope output) {
    emscripten::val message = emscripten::val::object();
    message.set("payload", emscripten::val(output.payload));
    message.set("variantIndex", static_cast<int>(output.variant_index));
    message.set("connectionId", static_cast<int>(output.connection_id));
    message.set("clientId", static_cast<int>(output.client_id));
    emscripten::val::global()["postMessage"](message);
  };
  static std::unique_ptr<WorkerHost<Service>> host =
      std::make_unique<WorkerHost<Service>>(
          detail::build_variant_decoder<MessageTypes...>(), Service{}, push_output);
  detail::set_worker_dispatch([](Envelope envelope) {
    static_cast<void>(host->accept(envelope));
  });
  detail::install_worker_message_handler();
  detail::install_worker_main_loop_once();
}

}  // namespace graft

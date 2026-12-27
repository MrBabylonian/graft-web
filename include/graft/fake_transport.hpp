#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <typeindex>
#include <unordered_map>
#include <utility>
#include <vector>

#include "graft/worker_service.hpp"
#include "graft/transport.hpp"

namespace graft {

// Where fake worker outputs go: the queue the test drains, tagged
// with the worker service type and sharing mode the worker was spawned for.
struct FakeWorkerOutput {
  std::type_index service_type{typeid(void)};
  WorkerSharing sharing{WorkerSharing::Shared};
  Envelope envelope;
};

// One fake worker's view of its connection: every envelope the
// client side sent, in arrival order, plus the push the handler used
// to send outputs back.
struct FakeWorker {
  std::vector<Envelope> received;
  std::function<void(Envelope)> push_output;
};

// The worker transport for native tests: envelopes reach the fake
// worker in send order and outputs return through the queue the
// test drains, serialized by the real codecs on both legs, so codec
// and ordering bugs surface without a browser. Each spawned
// connection gets one fake worker.
class FakeWorkerTransport : public WorkerTransport {
 public:
  // Builds the fake worker for one worker service type: receives every
  // envelope (the test decodes it through the worker service's codec) and
  // holds the push callback for outputs.
  using WorkerBuilder =
      std::function<std::unique_ptr<FakeWorker>(std::function<void(Envelope)> on_output)>;

  void set_worker_builder(std::type_index service_type, WorkerBuilder builder) {
    builders_[service_type] = std::move(builder);
  }

  std::unique_ptr<WorkerConnection> spawn(std::type_index service_type, WorkerSharing sharing,
                                          std::function<void(Envelope output)> on_output) override {
    spawn_records_.push_back({service_type, sharing});
    auto builder_it = builders_.find(service_type);
    if (builder_it == builders_.end()) {
      return nullptr;
    }
    auto worker = builder_it->second(
        [this, service_type, sharing, &shared_routing = routing_](Envelope output) {
          if (shared_routing) {
            graft::detail::route_worker_output(*shared_routing, output);
          }
          outputs_.push_back(FakeWorkerOutput{service_type, sharing, output});
        });
    auto connection = std::make_unique<WorkerConnection>();
    auto* raw = worker.get();
    connection->on_output = [raw](Envelope envelope) {
      raw->received.push_back(std::move(envelope));
      if (raw->push_output) {
        raw->push_output(std::move(envelope));
      }
    };
    workers_.push_back(std::move(worker));
    return connection;
  }

  // Points the fake worker's outputs at a client's routing so the
  // port-delivery path (route_worker_output) runs like the browser glue.
  void set_routing(graft::detail::ClientSharedState& shared) { routing_ = &shared; }

  // The spawned workers, in spawn order, for test assertions.
  [[nodiscard]] const std::vector<std::pair<std::type_index, WorkerSharing>>& spawn_records()
      const noexcept {
    return spawn_records_;
  }

  // Outputs pushed back by fake workers, in order.
  [[nodiscard]] const std::vector<FakeWorkerOutput>& outputs() const noexcept { return outputs_; }

  // The fake workers themselves, in spawn order.
  [[nodiscard]] const std::vector<std::unique_ptr<FakeWorker>>& workers() const noexcept {
    return workers_;
  }

 private:
  std::unordered_map<std::type_index, WorkerBuilder> builders_;
  std::vector<std::pair<std::type_index, WorkerSharing>> spawn_records_;
  std::vector<FakeWorkerOutput> outputs_;
  std::vector<std::unique_ptr<FakeWorker>> workers_;
  graft::detail::ClientSharedState* routing_{nullptr};
};

}  // namespace graft
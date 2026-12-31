#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <string>
#include <utility>
#include <variant>

#include "graft/worker_service.hpp"
#include "graft/error.hpp"
#include "graft/failure_reporter.hpp"
#include "graft/transport.hpp"

namespace graft {

// The worker side of one worker service connection: feeds envelopes to
// update in arrival order and pushes what the worker service produced back
// through the sink given at construction. The browser implementation
// runs this inside the web worker; the fake transport runs it on the
// main thread through the same codec table.
template <typename Service>
class WorkerHost {
 public:
  using Message = typename Service::Message;

  // `decoder` reconstructs the worker service's Message variant from an
  // envelope; `push_output` carries outputs back across the
  // boundary. Build both through WorkerClient's codec machinery.
  WorkerHost(detail::VariantDecoder<Message> decoder, Service service,
              std::function<void(Envelope output)> push_output)
      : decoder_(std::move(decoder)), service_(std::move(service)), push_output_(std::move(push_output)) {
    if constexpr (requires(Service& service, std::function<void(Envelope)> sink) {
                    service.set_output_sink(std::move(sink));
                  }) {
      service_.set_output_sink(push_output_);
    }
  }

  // One inbound envelope from the transport. Messages reach update
  // in arrival order; a decode failure is reported once and returned
  // to the caller, never echoed back as output.
  std::expected<void, DecodeError> accept(const Envelope& envelope) {
    auto message = decoder_(envelope);
    if (!message.has_value()) {
      const DecodeError error = message.error();
      FailureReporter::shared().report_recoverable("worker message decode failed: " +
                                                   error.payload());
      return std::unexpected(error);
    }
    service_.update(message.value());
    return {};
  }

  // The worker service pushes results back through this: the payload is the
  // encoded output message, and connection id 0 marks a broadcast
  // to every client of the worker service.
  void push(std::size_t variant_index, std::string message_json,
            std::uint64_t connection_id = 0, std::uint64_t client_id = 0) {
    push_output_(Envelope{variant_index, std::move(message_json), connection_id, client_id});
  }

 private:
  detail::VariantDecoder<Message> decoder_;
  Service service_;
  std::function<void(Envelope output)> push_output_;
};

}  // namespace graft
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <string>
#include <type_traits>
#include <variant>

#include "graft/failure_reporter.hpp"

namespace graft {

// Returned when a message crossing the worker service transport fails to
// decode. The malformed payload rides along; the message is never
// dropped silently.
class DecodeError {
 public:
  explicit DecodeError(std::string payload) : payload_(std::move(payload)) {}

  [[nodiscard]] const std::string& payload() const noexcept { return payload_; }

 private:
  std::string payload_;
};

// Reports one worker message decode failure through the shared failure
// reporter, naming the payload that failed. The worker host and the
// use_worker listener share this report.
inline void report_worker_decode_failure(const DecodeError& error) {
  FailureReporter::shared().report_recoverable("worker message decode failed: " + error.payload());
}

// One worker service class defines this shape:
//
//   using Message = std::variant<Start, Tick>;
//   class CounterService {
//    public:
//     void update(Message message);
//     static void register_worker_module();  // worker entry point
//   };
//
// The worker side instantiates the worker service, feeds every incoming
// message to update in arrival order, and pushes whatever the
// worker service produces back through its port.
template <typename ServiceType>
concept WorkerService = requires(ServiceType service, typename ServiceType::Message message) {
  { service.update(message) };
  typename ServiceType::Message;
  { ServiceType::register_worker_module() };
};

// JSON wire format for one message type. Every alternative of a
// worker service's Message variant needs its own codec. encode_message
// serializes the message to JSON; decode_message parses it back,
// failing with a DecodeError on malformed input.
template <typename MessageType>
concept MessageCodec = requires(const MessageType& message, const std::string& json) {
  { MessageType::codec().encode_message(message) } -> std::same_as<std::string>;
  { MessageType::codec().decode_message(json) }
      -> std::same_as<std::expected<MessageType, DecodeError>>;
} && requires { MessageType::codec(); };

// The JSON envelope every worker service message crosses the worker boundary
// in. The payload is the codec-encoded message; the envelope carries
// the variant index so the receiving side picks the right codec,
// plus the routing fields the transport uses. Connection id 0 marks
// an output the worker service broadcasts to every client.
struct Envelope {
  std::size_t variant_index{0};
  std::string payload;
  std::uint64_t connection_id{0};
  std::uint64_t client_id{0};

  bool operator==(const Envelope&) const = default;
};

}  // namespace graft
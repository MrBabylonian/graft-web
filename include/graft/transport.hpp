#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <string>
#include <tuple>
#include <type_traits>
#include <typeindex>
#include <unordered_map>
#include <utility>
#include <variant>

#include "graft/worker_service.hpp"
#include "graft/error.hpp"

namespace graft {

// How many worker instances of one worker service type exist. Shared keeps
// a single worker shared by every client; Dedicated spawns one
// worker per client.
enum class WorkerSharing { Shared, Dedicated };

// One live worker connection. Envelopes go out in send order; the
// worker consumes them and pushes outputs back through the sink
// installed by the transport.
struct WorkerConnection {
  virtual ~WorkerConnection() = default;
  std::function<void(Envelope envelope)> send;
};

// Where worker connections come from. The browser implementation
// spawns real web workers running the registered wasm entry point;
// tests use an in-memory fake. The transport opens a connection per
// Shared worker service type, or per client for Dedicated sharing, and drops it
// (terminating the worker) when the last client drops.
class WorkerTransport {
 public:
  virtual ~WorkerTransport() = default;

  virtual std::unique_ptr<WorkerConnection> spawn(std::type_index service_type, WorkerSharing sharing,
                                                   std::function<void(Envelope output)> on_output) =
      0;
};

namespace detail {

// The variant index of one message type within the worker service's Message
// variant. Envelopes carry the index so both sides pick the right
// codec. Unrolling the variant's alternatives at compile time.
template <typename MessageType, std::size_t Index, typename... Alternatives>
struct VariantIndexOf;

template <typename MessageType, std::size_t Index>
struct VariantIndexOf<MessageType, Index> {
  static constexpr std::size_t value = static_cast<std::size_t>(-1);
};

template <typename MessageType, std::size_t Index, typename First, typename... Rest>
struct VariantIndexOf<MessageType, Index, First, Rest...> {
  static constexpr std::size_t value =
      std::is_same_v<First, MessageType>
          ? Index
          : VariantIndexOf<MessageType, Index + 1, Rest...>::value;
};

template <typename T>
struct IsVariant : std::false_type {};

template <typename... Alternatives>
struct IsVariant<std::variant<Alternatives...>> : std::true_type {};

template <typename Message>
constexpr std::size_t unpacked_variant_size =
    std::variant_size_v<std::conditional_t<IsVariant<Message>::value, Message,
                                           std::variant<std::monostate>>>;

template <typename MessageType, typename Message>
inline constexpr std::size_t message_variant_index = [] {
  if constexpr (IsVariant<Message>::value) {
    constexpr std::size_t alternative_count = std::variant_size_v<Message>;
    std::size_t found = static_cast<std::size_t>(-1);
    [&]<std::size_t... Indices>(std::index_sequence<Indices...>) {
      ((std::is_same_v<std::variant_alternative_t<Indices, Message>, MessageType> &&
                found == static_cast<std::size_t>(-1)
            ? (found = Indices, 0)
            : 0),
       ...);
    }(std::make_index_sequence<alternative_count>{});
    return found;
  } else {
    return static_cast<std::size_t>(-1);
  }
}();

// Reconstructs the worker service's Message variant from an envelope: the
// variant index picks the alternative's codec, which parses the
// payload. Build with build_variant_decoder<MessageTypes...>.
template <typename Message>
using VariantDecoder = std::function<std::expected<Message, DecodeError>(const Envelope&)>;

template <std::size_t Index, typename... MessageTypes>
std::expected<std::variant<MessageTypes...>, DecodeError> decode_alternative_at(
    std::size_t variant_index, const std::string& payload) {
  if constexpr (sizeof...(MessageTypes) == 0) {
    return std::unexpected{DecodeError{payload}};  // unreachable: index bounded above
  } else {
    using Alternative = std::tuple_element_t<Index, std::tuple<MessageTypes...>>;
    if (variant_index == Index) {
      auto message = Alternative::codec().decode_message(payload);
      if (!message.has_value()) {
        return std::unexpected(message.error());
      }
      return std::variant<MessageTypes...>{message.value()};
    }
    if constexpr (Index + 1 < sizeof...(MessageTypes)) {
      return decode_alternative_at<Index + 1, MessageTypes...>(variant_index, payload);
    }
    return std::unexpected{DecodeError{payload}};
  }
}

template <typename... MessageTypes>
VariantDecoder<std::variant<MessageTypes...>> build_variant_decoder() {
  return [](const Envelope& envelope) -> std::expected<std::variant<MessageTypes...>, DecodeError> {
    constexpr std::size_t alternative_count = sizeof...(MessageTypes);
    if (envelope.variant_index >= alternative_count) {
      return std::unexpected{DecodeError{envelope.payload}};
    }
    return decode_alternative_at<0, MessageTypes...>(envelope.variant_index, envelope.payload);
  };
}

// The client's shared state, so Handle copies share one channel,
// connection map and output listener.
struct ClientSharedState {
  std::shared_ptr<WorkerTransport> transport;
  std::type_index service_type{typeid(void)};
  WorkerSharing sharing{WorkerSharing::Shared};
  std::unordered_map<std::uint64_t, std::unique_ptr<WorkerConnection>> connections;
  std::uint64_t next_client_id{1};
  std::uint64_t next_connection_id{1};
  std::function<void(std::uint64_t client_id, Envelope output)> on_output;
  std::unordered_map<std::uint64_t, std::uint64_t> client_connection;  // client -> connection
};

// Sends one envelope over its connection, in order.
void send_over_connection(ClientSharedState& shared, Envelope envelope);

// Returns the connection a client sends over, spawning the worker
// on first need: with Shared, a worker service has one connection;
// with Dedicated, each client gets its own. A failed spawn (null
// WorkerConnection) returns the no-connection sentinel 0 and is
// not cached, so the next send retries the spawn. The spawn sink
// holds only a weak reference to the shared state, so a late worker
// output after the client state is gone is dropped.
std::uint64_t ensure_client_connection(const std::shared_ptr<ClientSharedState>& shared,
                                       std::uint64_t client_id);

// Removes one client's connection registration; terminates the
// worker when nothing uses the connection any more.
void release_client_connection(ClientSharedState& shared, std::uint64_t client_id);

// Shared ownership block for Handle copies: its destructor is the
// only disconnect path, so only the last copy's expiry releases the
// client's connection.
struct HandleOwnership {
  HandleOwnership(std::shared_ptr<ClientSharedState> shared, std::uint64_t client_id)
      : shared(std::move(shared)), client_id(client_id) {}
  ~HandleOwnership() {
    if (shared && client_id != 0) {
      release_client_connection(*shared, client_id);
    }
  }
  std::shared_ptr<ClientSharedState> shared;
  std::uint64_t client_id{0};
};

// Routes a raw worker envelope to its client (connection id 0
// broadcasts to every live client). The fake transport and the
// browser worker glue call this.
void route_worker_output(ClientSharedState& shared, Envelope output);

}  // namespace detail

// The transport-side connection manager for one worker service type.
// Components get copyable Handle values (the runtime hands them out
// from use_worker); every handle sends through the worker service's shared
// worker connection(s), in send order.
template <typename Service>
class WorkerClient {
 public:
  using Message = typename Service::Message;
  static constexpr std::size_t kMessageCount = std::variant_size_v<Message>;

  // Builds the client and its variant decoder for a message pack.
  template <typename... MessageTypes>
  static std::shared_ptr<WorkerClient<Service>> create(std::shared_ptr<WorkerTransport> transport,
                                                    WorkerSharing sharing) {
    auto client =
        std::shared_ptr<WorkerClient<Service>>(new WorkerClient<Service>(std::move(transport), sharing));
    client->decoder_ = detail::build_variant_decoder<MessageTypes...>();
    return client;
  }

  // A copyable handle for one component connection. The first handle
  // spawns the worker; destroying handles disconnects, and the last
  // one terminates the worker.
  class Handle {
   public:
    Handle() = default;  // empty: client_id() == 0, send is a no-op
    Handle(const Handle&) = default;
    Handle& operator=(const Handle&) = default;
    Handle(Handle&&) = default;
    Handle& operator=(Handle&&) = default;
    // ~Handle() is defaulted: the shared_ptr member expires the block,
    // and only the last copy's expiry disconnects.

    // Sends one message to the worker, encoded through its codec.
    // Messages from every handle arrive in send order.
    template <MessageCodec MessageType>
    void send(MessageType message) const {
      if (!block_ || block_->client_id == 0) {
        return;
      }
      static_assert(detail::message_variant_index<MessageType, Message> < kMessageCount,
                    "message type must be an alternative of the worker service's Message variant");
      const std::size_t variant_index = detail::message_variant_index<MessageType, Message>;
      const std::string message_json = MessageType::codec().encode_message(message);
      const std::uint64_t connection_id =
          detail::ensure_client_connection(block_->shared, block_->client_id);
      detail::send_over_connection(
          *block_->shared,
          Envelope{variant_index, message_json, connection_id, block_->client_id});
    }

    [[nodiscard]] std::uint64_t client_id() const noexcept {
      return block_ ? block_->client_id : 0;
    }

   private:
    friend class WorkerClient;

    explicit Handle(std::shared_ptr<detail::HandleOwnership> block)
        : block_(std::move(block)) {}

    std::shared_ptr<detail::HandleOwnership> block_;
  };

  Handle handle();

  // Reconstructs the message an envelope carries, through the codec
  // table. Decode failures surface as DecodeError carrying the
  // offending payload; the message is never dropped silently.
  std::expected<Message, DecodeError> decode(const Envelope& envelope) const {
    return decoder_(envelope);
  }

  // Sets where worker outputs go: (client id, envelope) per
  // delivery; broadcast outputs arrive once per live client.
  void set_output_listener(
      std::function<void(std::uint64_t client_id, Envelope output)> listener) {
    shared_->on_output = std::move(listener);
  }

  // The send-only dispatcher form: a copyable callable bound to
  // this client and one message type. It sends without naming the
  // client type at the call site, and outlives the client object
  // (the shared state stays alive through the callable). The
  // connection is resolved on each invocation, so a dispatcher
  // created before its worker service is registered retries the
  // spawn on the next call instead of reusing a failed one.
  template <MessageCodec MessageType>
  auto dispatcher() {
    const std::uint64_t client_id = shared_->next_client_id++;
    return [shared = shared_, client_id](const MessageType& message) {
      const std::size_t variant_index = detail::message_variant_index<MessageType, Message>;
      const std::string message_json = MessageType::codec().encode_message(message);
      const std::uint64_t connection_id = detail::ensure_client_connection(shared, client_id);
      detail::send_over_connection(
          *shared, Envelope{variant_index, message_json, connection_id, client_id});
    };
  }

  [[nodiscard]] WorkerSharing sharing() const noexcept { return shared_->sharing; }
  [[nodiscard]] std::shared_ptr<WorkerTransport> transport() const noexcept {
    return shared_->transport;
  }
  [[nodiscard]] detail::ClientSharedState& shared_state() const noexcept { return *shared_; }

 private:
  WorkerClient(std::shared_ptr<WorkerTransport> transport, WorkerSharing sharing) {
    shared_ = std::make_shared<detail::ClientSharedState>();
    shared_->transport = std::move(transport);
    shared_->sharing = sharing;
    shared_->service_type = typeid(Service);
  }

  std::shared_ptr<detail::ClientSharedState> shared_;
  detail::VariantDecoder<Message> decoder_;
};


template <typename Service>
auto WorkerClient<Service>::handle() -> Handle {
  auto block = std::make_shared<detail::HandleOwnership>(shared_, shared_->next_client_id++);
  return Handle{std::move(block)};
}

}  // namespace graft

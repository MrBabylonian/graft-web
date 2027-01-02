#include <gtest/gtest.h>

#include <functional>
#include <memory>
#include <string>
#include <typeindex>
#include <utility>
#include <variant>
#include <vector>

#include "graft/worker_service.hpp"
#include "graft/worker_host.hpp"
#include "graft/failure_reporter.hpp"
#include "graft/fake_transport.hpp"
#include "graft/transport.hpp"

namespace {

// One message alternative with a hand-written JSON codec: the
// payload is the integer it carries, quoted for wire realism.
struct Ping {
  int sequence{0};

  struct Codec {
    static std::string encode_message(const Ping& message) {
      return "{\"sequence\":" + std::to_string(message.sequence) + "}";
    }
    static std::expected<Ping, graft::DecodeError> decode_message(const std::string& json) {
      const std::string marker = "\"sequence\":";
      const auto value_start = json.find(marker);
      if (value_start == std::string::npos) {
        return std::unexpected{graft::DecodeError{json}};
      }
      const auto digits_start = value_start + marker.size();
      const auto digits_end = json.find('}', digits_start);
      if (digits_end == std::string::npos) {
        return std::unexpected{graft::DecodeError{json}};
      }
      try {
        return Ping{std::stoi(json.substr(digits_start, digits_end - digits_start))};
      } catch (const std::exception&) {
        return std::unexpected{graft::DecodeError{json}};
      }
    }
  };

  static constexpr Codec& codec() {
    static Codec instance;
    return instance;
  }
};

struct Stop {
  struct Codec {
    static std::string encode_message(const Stop&) { return "{\"stop\":true}"; }
    static std::expected<Stop, graft::DecodeError> decode_message(const std::string& json) {
      if (json.find("\"stop\":true") == std::string::npos) {
        return std::unexpected{graft::DecodeError{json}};
      }
      return Stop{};
    }
  };

  static constexpr Codec& codec() {
    static Codec instance;
    return instance;
  }
};

// The result the worker service pushes back: echoes the ping count.
struct pong {
  int count{0};

  struct Codec {
    static std::string encode_message(const pong& message) {
      return "{\"count\":" + std::to_string(message.count) + "}";
    }
    static std::expected<pong, graft::DecodeError> decode_message(const std::string& json) {
      const std::string marker = "\"count\":";
      const auto value_start = json.find(marker);
      if (value_start == std::string::npos) {
        return std::unexpected{graft::DecodeError{json}};
      }
      const auto digits_start = value_start + marker.size();
      const auto digits_end = json.find('}', digits_start);
      if (digits_end == std::string::npos) {
        return std::unexpected{graft::DecodeError{json}};
      }
      try {
        return pong{std::stoi(json.substr(digits_start, digits_end - digits_start))};
      } catch (const std::exception&) {
        return std::unexpected{graft::DecodeError{json}};
      }
    }
  };

  static constexpr Codec& codec() {
    static Codec instance;
    return instance;
  }
};

using CounterMessage = std::variant<Ping, Stop>;

// The worker service under test: counts pings, pushes a pong per ping with
// the running count, stops on Stop.
class CounterService {
 public:
  using Message = CounterMessage;

  void update(Message message) {
    std::visit(
        [this](const auto& alternative) {
          using MessageType = std::decay_t<decltype(alternative)>;
          if constexpr (std::is_same_v<MessageType, Ping>) {
            count_ += alternative.sequence;
            push(std::type_index(typeid(pong)), pong{count_});
          } else if constexpr (std::is_same_v<MessageType, Stop>) {
            stopped_ = true;
          }
        },
        message);
  }

  void set_output_sink(std::function<void(graft::Envelope)> sink) {
    push_output_ = std::move(sink);
  }

  static void register_worker_module() {}

  [[nodiscard]] int count() const noexcept { return count_; }
  [[nodiscard]] bool stopped() const noexcept { return stopped_; }

 private:
  template <typename OutputType>
  void push(std::type_index, OutputType output) {
    if (push_output_) {
      push_output_(graft::Envelope{variant_index_of<OutputType>(),
                                   OutputType::codec().encode_message(output), connection_id_,
                                   client_id_});
    }
  }

  template <typename OutputType>
  static constexpr std::size_t variant_index_of() {
    static_assert(std::is_same_v<OutputType, pong>);
    return 0;
  }

  void set_routing(std::uint64_t connection_id, std::uint64_t client_id) {
    connection_id_ = connection_id;
    client_id_ = client_id;
  }

  std::function<void(graft::Envelope)> push_output_;
  int count_{0};
  bool stopped_{false};
  std::uint64_t connection_id_{0};
  std::uint64_t client_id_{0};
};

static_assert(graft::WorkerService<CounterService>);
static_assert(graft::MessageCodec<Ping>);
static_assert(graft::MessageCodec<Stop>);

using DeliveredOutput = std::pair<std::uint64_t, graft::Envelope>;

void register_counter_builder(const std::shared_ptr<graft::FakeWorkerTransport>& fake) {
  fake->set_worker_builder(
      std::type_index(typeid(CounterService)),
      [](std::function<void(graft::Envelope)> on_output) {
        auto worker = std::make_unique<graft::FakeWorker>();
        worker->push_output = std::move(on_output);
        return worker;
      });
}

std::shared_ptr<graft::FakeWorkerTransport> counter_fake() {
  auto fake = std::make_shared<graft::FakeWorkerTransport>();
  register_counter_builder(fake);
  return fake;
}

// A transport whose spawned connection has no send callback installed.
class SendlessConnectionTransport : public graft::WorkerTransport {
 public:
  std::unique_ptr<graft::WorkerConnection> spawn(
      std::type_index, graft::WorkerSharing, std::function<void(graft::Envelope)>) override {
    ++spawn_count;
    return std::make_unique<graft::WorkerConnection>();
  }

  int spawn_count{0};
};

// A counter worker service whose pushes carry its routing, so the fake
// transport can deliver outputs back to the right client.
class RoutedCounterService : public CounterService {
 public:
  void update(CounterMessage message) {
    CounterService::update(std::move(message));
  }
};

// The send-only dispatcher form: a free function bound to one
// message type, callable without naming the client type at the
// call site.
TEST(ServiceTest, DispatcherFormSendsWithoutNamingTheClientType) {
  auto fake = counter_fake();
  auto client = graft::WorkerClient<CounterService>::create<Ping, Stop>(fake, graft::WorkerSharing::Shared);

  const auto dispatch_ping = client->template dispatcher<Ping>();
  dispatch_ping(Ping{7});
  dispatch_ping(Ping{9});

  ASSERT_EQ(fake->spawn_records().size(), 1u);
  const auto& received = fake->workers()[0]->received;
  ASSERT_EQ(received.size(), 2u);
  EXPECT_EQ(received[0].payload, "{\"sequence\":7}");
  EXPECT_EQ(received[1].payload, "{\"sequence\":9}");

  // The dispatcher stays usable after the binding goes out of scope.
  const auto kept_dispatcher = dispatch_ping;
  kept_dispatcher(Ping{11});
  EXPECT_EQ(received.size(), 3u);
  EXPECT_EQ(received[2].payload, "{\"sequence\":11}");
}

TEST(ServiceTest, CodecRoundTrips) {
  const Ping original{42};
  const std::string encoded = Ping::codec().encode_message(original);
  const auto decoded = Ping::codec().decode_message(encoded);
  ASSERT_TRUE(decoded.has_value());
  EXPECT_EQ(decoded->sequence, 42);

  const auto failed = Ping::codec().decode_message("{\"wrong\":1}");
  EXPECT_FALSE(failed.has_value());
  EXPECT_EQ(failed.error().payload(), "{\"wrong\":1}");
}

TEST(ServiceTest, SharedModeSpawnsOneWorkerSharedByEveryClient) {
  auto fake = counter_fake();
  auto client = graft::WorkerClient<CounterService>::create<Ping, Stop>(fake, graft::WorkerSharing::Shared);

  auto first = client->handle();
  auto second = client->handle();
  first.send(Ping{1});
  second.send(Ping{2});

  EXPECT_EQ(fake->spawn_records().size(), 1u);
  EXPECT_EQ(fake->spawn_records()[0].second, graft::WorkerSharing::Shared);
}

TEST(ServiceTest, DedicatedModeSpawnsOneWorkerPerClient) {
  auto fake = counter_fake();
  auto client = graft::WorkerClient<CounterService>::create<Ping, Stop>(fake, graft::WorkerSharing::Dedicated);

  auto first = client->handle();
  auto second = client->handle();
  first.send(Ping{1});
  second.send(Ping{2});

  EXPECT_EQ(fake->spawn_records().size(), 2u);
  EXPECT_EQ(fake->spawn_records()[0].second, graft::WorkerSharing::Dedicated);
  EXPECT_EQ(fake->spawn_records()[1].second, graft::WorkerSharing::Dedicated);
}

TEST(ServiceTest, MessagesReachTheWorkerInSendOrder) {
  auto fake = counter_fake();
  auto client = graft::WorkerClient<CounterService>::create<Ping, Stop>(fake, graft::WorkerSharing::Shared);
  auto handle = client->handle();

  handle.send(Ping{1});
  handle.send(Stop{});
  handle.send(Ping{3});

  ASSERT_EQ(fake->workers().size(), 1u);
  const auto& received = fake->workers()[0]->received;
  ASSERT_EQ(received.size(), 3u);
  EXPECT_EQ(received[0].variant_index, 0u);  // Ping
  EXPECT_EQ(received[1].variant_index, 1u);  // Stop
  EXPECT_EQ(received[2].variant_index, 0u);  // Ping
  EXPECT_EQ(received[2].payload, "{\"sequence\":3}");
}

TEST(ServiceTest, PortDeliversWorkerOutputsToTheClient) {
  auto fake = counter_fake();
  auto client = graft::WorkerClient<CounterService>::create<Ping, Stop>(fake, graft::WorkerSharing::Shared);
  auto handle = client->handle();

  std::vector<DeliveredOutput> delivered;
  client->set_output_listener(
      [&delivered](std::uint64_t client_id, graft::Envelope output) {
        delivered.emplace_back(client_id, std::move(output));
      });

  handle.send(Ping{5});

  // The fake worker's sink already routed the echoed Ping{5} through
  // the client; that is the first delivery. Now simulate the worker service's
  // port pushing a result back through the same sink.
  ASSERT_FALSE(fake->workers().empty());
  auto& worker = fake->workers()[0];
  worker->push_output(graft::Envelope{0, "{\"count\":5}", 0, handle.client_id()});

  // First delivery: the worker sink echoing the Ping back; second:
  // the port's pong.
  ASSERT_EQ(delivered.size(), 2u);
  EXPECT_EQ(delivered[1].first, handle.client_id());
  EXPECT_EQ(delivered[1].second.payload, "{\"count\":5}");

  auto decoded = pong::codec().decode_message(delivered[1].second.payload);
  ASSERT_TRUE(decoded.has_value());
  EXPECT_EQ(decoded->count, 5);
}

// Label: behaviour-change — RED on base: connection-only routing (`src/transport.cpp:55-75`) delivers both replies to the first-enumerated client; discriminating: each Shared handle receives only its own `client_id` reply.
TEST(ServiceTest, SharedClientsEachReceiveOnlyTheirOwnReplies) {
  auto fake = counter_fake();
  auto client = graft::WorkerClient<CounterService>::create<Ping, Stop>(fake, graft::WorkerSharing::Shared);
  auto first = client->handle();
  auto second = client->handle();
  first.send(Ping{1});
  second.send(Ping{2});
  ASSERT_EQ(fake->spawn_records().size(), 1u);
  const std::uint64_t connection_id = client->shared_state().client_connection.at(first.client_id());
  std::vector<DeliveredOutput> delivered;
  client->set_output_listener(
      [&delivered](std::uint64_t client_id, graft::Envelope output) {
        delivered.emplace_back(client_id, std::move(output));
      });
  fake->workers()[0]->push_output(graft::Envelope{0, "{\"count\":10}", connection_id, first.client_id()});
  fake->workers()[0]->push_output(graft::Envelope{0, "{\"count\":20}", connection_id, second.client_id()});
  ASSERT_EQ(delivered.size(), 2u);
  EXPECT_EQ(delivered[0].first, first.client_id());
  EXPECT_EQ(delivered[0].second.payload, "{\"count\":10}");
  EXPECT_EQ(delivered[1].first, second.client_id());
  EXPECT_EQ(delivered[1].second.payload, "{\"count\":20}");
}

// Label: preservation pin — NOT a routing RED: separate connections per Dedicated client already deliver correctly under base connection-based routing once the fake sink is fixed; must stay passing after Step 3 (no routing change needed for this test).
TEST(ServiceTest, DedicatedClientsEachReceiveOnlyTheirOwnReplies) {
  auto fake = counter_fake();
  auto client = graft::WorkerClient<CounterService>::create<Ping, Stop>(fake, graft::WorkerSharing::Dedicated);
  auto first = client->handle();
  auto second = client->handle();
  first.send(Ping{1});
  second.send(Ping{2});
  ASSERT_EQ(fake->spawn_records().size(), 2u);
  const std::uint64_t first_connection = client->shared_state().client_connection.at(first.client_id());
  const std::uint64_t second_connection = client->shared_state().client_connection.at(second.client_id());
  ASSERT_NE(first_connection, second_connection);
  std::vector<DeliveredOutput> delivered;
  client->set_output_listener(
      [&delivered](std::uint64_t client_id, graft::Envelope output) {
        delivered.emplace_back(client_id, std::move(output));
      });
  fake->workers()[0]->push_output(graft::Envelope{0, "{\"count\":1}", first_connection, first.client_id()});
  fake->workers()[1]->push_output(graft::Envelope{0, "{\"count\":2}", second_connection, second.client_id()});
  ASSERT_EQ(delivered.size(), 2u);
  EXPECT_EQ(delivered[0].first, first.client_id());
  EXPECT_EQ(delivered[0].second.payload, "{\"count\":1}");
  EXPECT_EQ(delivered[1].first, second.client_id());
  EXPECT_EQ(delivered[1].second.payload, "{\"count\":2}");
}

// Label: preservation pin — NOT a routing RED: `client_id == 0 && connection_id == 0` broadcast to every live client once already holds under base connection-based routing once the fake sink is fixed; must stay passing after Step 3.
TEST(ServiceTest, BroadcastGoesToEveryLiveClientOnce) {
  auto fake = counter_fake();
  auto client = graft::WorkerClient<CounterService>::create<Ping, Stop>(fake, graft::WorkerSharing::Shared);
  auto first = client->handle();
  auto second = client->handle();
  first.send(Ping{1});
  second.send(Ping{2});
  std::vector<DeliveredOutput> delivered;
  client->set_output_listener(
      [&delivered](std::uint64_t client_id, graft::Envelope output) {
        delivered.emplace_back(client_id, std::move(output));
      });
  fake->workers()[0]->push_output(graft::Envelope{0, "{\"count\":99}", 0, 0});
  ASSERT_EQ(delivered.size(), 2u);
  EXPECT_NE(delivered[0].first, delivered[1].first);
  EXPECT_EQ(delivered[0].second.payload, "{\"count\":99}");
  EXPECT_EQ(delivered[1].second.payload, "{\"count\":99}");
}

// Label: behaviour-change — RED on base: connection-zero addressed output is broadcast to both clients instead of only the addressed `client_id` client.
TEST(ServiceTest, AddressedOutputWithConnectionZeroGoesOnlyToThatClient) {
  auto fake = counter_fake();
  auto client = graft::WorkerClient<CounterService>::create<Ping, Stop>(fake, graft::WorkerSharing::Shared);
  auto first = client->handle();
  auto second = client->handle();
  first.send(Ping{1});
  second.send(Ping{2});
  std::vector<DeliveredOutput> delivered;
  client->set_output_listener(
      [&delivered](std::uint64_t client_id, graft::Envelope output) {
        delivered.emplace_back(client_id, std::move(output));
      });
  fake->workers()[0]->push_output(graft::Envelope{0, "{\"count\":7}", 0, second.client_id()});
  ASSERT_EQ(delivered.size(), 1u);
  EXPECT_EQ(delivered[0].first, second.client_id());
  EXPECT_EQ(delivered[0].second.payload, "{\"count\":7}");
}

// Label: behaviour-change — RED on base: connection-only routing falls back to the matching connection's client instead of dropping a reply whose `connection_id` does not match the addressed `client_id`.
TEST(ServiceTest, OutputWithMismatchedConnectionIsDropped) {
  // One Dedicated WorkerClient with two handles: client ids 1 and 2,
  // connection ids 1 and 2. A reply addressed to the first handle's
  // client id but carrying the second handle's real connection id must
  // drop, not fall back to the second client.
  auto fake = counter_fake();
  auto client =
      graft::WorkerClient<CounterService>::create<Ping, Stop>(fake, graft::WorkerSharing::Dedicated);
  auto first = client->handle();
  auto second = client->handle();
  first.send(Ping{1});
  second.send(Ping{2});
  ASSERT_EQ(fake->spawn_records().size(), 2u);
  ASSERT_EQ(fake->workers().size(), 2u);
  ASSERT_EQ(first.client_id(), 1u);
  ASSERT_EQ(second.client_id(), 2u);
  const std::uint64_t first_connection =
      client->shared_state().client_connection.at(first.client_id());
  const std::uint64_t second_connection =
      client->shared_state().client_connection.at(second.client_id());
  ASSERT_EQ(first_connection, 1u);
  ASSERT_EQ(second_connection, 2u);
  std::vector<DeliveredOutput> delivered;
  client->set_output_listener(
      [&delivered](std::uint64_t client_id, graft::Envelope output) {
        delivered.emplace_back(client_id, std::move(output));
      });
  // The echoed Pings arrived before the listener was installed, so the
  // baseline is empty. Deliver one correctly addressed reply first so
  // the mismatched pushes below are measured against a live listener.
  ASSERT_TRUE(delivered.empty());
  fake->workers()[0]->push_output(
      graft::Envelope{0, "{\"count\":8}", first_connection, first.client_id()});
  ASSERT_EQ(delivered.size(), 1u);
  EXPECT_EQ(delivered[0].first, first.client_id());
  EXPECT_EQ(delivered[0].second.payload, "{\"count\":8}");
  // Addressed to the first client's id with the second client's real
  // connection id: dropped through either worker's sink, leaving the
  // delivery count unchanged.
  fake->workers()[0]->push_output(
      graft::Envelope{0, "{\"count\":7}", second_connection, first.client_id()});
  fake->workers()[1]->push_output(
      graft::Envelope{0, "{\"count\":7}", second_connection, first.client_id()});
  EXPECT_EQ(delivered.size(), 1u);
}

// Label: behaviour-change — RED on base: connection-only routing delivers an unknown-`client_id` output to the connection's client instead of dropping it.
TEST(ServiceTest, OutputForUnknownClientIsDropped) {
  auto fake = counter_fake();
  auto client = graft::WorkerClient<CounterService>::create<Ping, Stop>(fake, graft::WorkerSharing::Shared);
  auto handle = client->handle();
  handle.send(Ping{1});
  std::vector<DeliveredOutput> delivered;
  client->set_output_listener(
      [&delivered](std::uint64_t client_id, graft::Envelope output) {
        delivered.emplace_back(client_id, std::move(output));
      });
  fake->workers()[0]->push_output(graft::Envelope{0, "{\"count\":7}", 0, 9999});
  EXPECT_TRUE(delivered.empty());
}

// Label: behaviour-change — RED on base: a live `connection_id` with `client_id == 0` is delivered via the connection instead of being dropped.
TEST(ServiceTest, OutputWithClientZeroAndConnectionIsDropped) {
  // A live connection id with client_id == 0 identifies no client: drop.
  auto fake = counter_fake();
  auto client = graft::WorkerClient<CounterService>::create<Ping, Stop>(fake, graft::WorkerSharing::Shared);
  auto handle = client->handle();
  handle.send(Ping{1});
  const std::uint64_t connection_id = client->shared_state().client_connection.at(handle.client_id());
  std::vector<DeliveredOutput> delivered;
  client->set_output_listener(
      [&delivered](std::uint64_t client_id, graft::Envelope output) {
        delivered.emplace_back(client_id, std::move(output));
      });
  fake->workers()[0]->push_output(graft::Envelope{0, "{\"count\":7}", connection_id, 0});
  EXPECT_TRUE(delivered.empty());
}

// Label: behaviour-change — RED on base/pre-Step-5: destroying the original copy releases the shared client id, so the kept copy spawns a second worker.
TEST(ServiceTest, HandleCopySurvivesDestructionOfOriginalAndSends) {
  auto fake = counter_fake();
  auto client = graft::WorkerClient<CounterService>::create<Ping, Stop>(fake, graft::WorkerSharing::Shared);
  auto copy = client->handle();
  {
    auto original = copy;
    original.send(Ping{1});
  }
  // The original copy is gone; the kept copy must still work on the same worker.
  copy.send(Ping{2});
  ASSERT_EQ(fake->spawn_records().size(), 1u);
  ASSERT_EQ(fake->workers().size(), 1u);
  const auto& received = fake->workers()[0]->received;
  ASSERT_EQ(received.size(), 2u);
  EXPECT_EQ(received[1].payload, "{\"sequence\":2}");
}

// Label: preservation pin — already passes on the base (defaulted copies share `client_id`); must stay passing, not claimed RED.
TEST(ServiceTest, HandleCopiesShareOneConnectionWhileAnyCopyLives) {
  auto fake = counter_fake();
  auto client = graft::WorkerClient<CounterService>::create<Ping, Stop>(fake, graft::WorkerSharing::Shared);
  auto first = client->handle();
  auto second = first;
  auto third = second;
  first.send(Ping{1});
  second.send(Ping{2});
  third.send(Ping{3});
  ASSERT_EQ(fake->spawn_records().size(), 1u);
  EXPECT_EQ(fake->workers()[0]->received.size(), 3u);
  EXPECT_EQ(client->shared_state().client_connection.size(), 1u);
}

// Label: preservation pin — already passes on the base; must stay passing, not claimed RED.
TEST(ServiceTest, LastHandleCopyDestroysConnectionAndNextHandleSpawnsFreshWorker) {
  auto fake = counter_fake();
  auto client = graft::WorkerClient<CounterService>::create<Ping, Stop>(fake, graft::WorkerSharing::Shared);
  {
    auto first = client->handle();
    auto copy = first;
    first.send(Ping{1});
    copy.send(Ping{2});
    EXPECT_EQ(fake->spawn_records().size(), 1u);
  }
  // Both copies destroyed: the connection is gone, so a new handle spawns fresh.
  auto next = client->handle();
  next.send(Ping{3});
  EXPECT_EQ(fake->spawn_records().size(), 2u);
}

// Label: behaviour-change — RED on base: no move operations, so `std::move` falls back to copy and `source.client_id()` stays 1.
TEST(ServiceTest, HandleMovedFromSendIsNoOp) {
  auto fake = counter_fake();
  auto client = graft::WorkerClient<CounterService>::create<Ping, Stop>(fake, graft::WorkerSharing::Shared);
  auto source = client->handle();
  auto destination = std::move(source);
  EXPECT_EQ(source.client_id(), 0u);
  source.send(Ping{1});
  EXPECT_TRUE(fake->spawn_records().empty());
  destination.send(Ping{2});
  EXPECT_EQ(fake->spawn_records().size(), 1u);
}

// Label: behaviour-change — RED on pre-Step-5: null `WorkerConnection` dereference; Step 5 null guard makes it pass.
TEST(ServiceTest, SendOverMissingBuilderIsNoOp) {
  auto fake = std::make_shared<graft::FakeWorkerTransport>();
  // No builder registered for CounterService: spawn returns nullptr.
  auto client = graft::WorkerClient<CounterService>::create<Ping, Stop>(fake, graft::WorkerSharing::Shared);
  auto handle = client->handle();
  EXPECT_NO_THROW(handle.send(Ping{1}));
  EXPECT_EQ(fake->spawn_records().size(), 1u);
  EXPECT_TRUE(fake->workers().empty());
}

// Label: behaviour-change — RED on base: a failed spawn is cached as the
// client's connection, so the retry after registration never spawns.
TEST(ServiceTest, SharedSendRetriesSpawnAfterUnregisteredService) {
  auto fake = std::make_shared<graft::FakeWorkerTransport>();
  // No builder registered for CounterService: spawn returns nullptr.
  auto client = graft::WorkerClient<CounterService>::create<Ping, Stop>(fake, graft::WorkerSharing::Shared);
  auto handle = client->handle();

  EXPECT_NO_THROW(handle.send(Ping{1}));
  EXPECT_EQ(fake->spawn_records().size(), 1u);
  EXPECT_TRUE(fake->workers().empty());
  EXPECT_TRUE(client->shared_state().client_connection.empty());
  EXPECT_TRUE(client->shared_state().connections.empty());

  register_counter_builder(fake);
  handle.send(Ping{2});

  EXPECT_EQ(fake->spawn_records().size(), 2u);
  ASSERT_EQ(fake->workers().size(), 1u);
  const auto& received = fake->workers()[0]->received;
  ASSERT_EQ(received.size(), 1u);
  EXPECT_EQ(received[0].payload, "{\"sequence\":2}");
}

// Label: behaviour-change — RED on base: the dispatcher captures the
// connection id at creation, so a failed spawn is never retried.
TEST(ServiceTest, DispatcherCreatedBeforeRegistrationRetriesOnInvocation) {
  auto fake = std::make_shared<graft::FakeWorkerTransport>();
  // No builder registered for CounterService: spawn returns nullptr.
  auto client = graft::WorkerClient<CounterService>::create<Ping, Stop>(fake, graft::WorkerSharing::Shared);

  const auto dispatch_ping = client->template dispatcher<Ping>();
  EXPECT_TRUE(fake->spawn_records().empty());

  EXPECT_NO_THROW(dispatch_ping(Ping{1}));
  EXPECT_EQ(fake->spawn_records().size(), 1u);
  EXPECT_TRUE(fake->workers().empty());

  register_counter_builder(fake);
  dispatch_ping(Ping{2});

  EXPECT_EQ(fake->spawn_records().size(), 2u);
  ASSERT_EQ(fake->workers().size(), 1u);
  const auto& received = fake->workers()[0]->received;
  ASSERT_EQ(received.size(), 1u);
  EXPECT_EQ(received[0].payload, "{\"sequence\":2}");
}

TEST(ServiceTest, LastClientDropTerminatesTheWorker) {
  auto fake = counter_fake();
  auto client = graft::WorkerClient<CounterService>::create<Ping, Stop>(fake, graft::WorkerSharing::Shared);

  {
    auto handle = client->handle();
    handle.send(Ping{1});
  }
  // The connection is gone: a new handle spawns a fresh worker.
  auto next = client->handle();
  next.send(Ping{2});
  EXPECT_EQ(fake->spawn_records().size(), 2u);
}

// Label: behaviour-change — RED on base: the spawn sink captures the shared state by reference, so a late fake-worker output after client-state destruction is a heap-use-after-free under ASan; discriminating: the weak sink drops the late output and the fake still records it.
TEST(ServiceTest, LateWorkerOutputAfterClientStateDestroyedIsDropped) {
  auto fake = counter_fake();
  {
    auto client =
        graft::WorkerClient<CounterService>::create<Ping, Stop>(fake, graft::WorkerSharing::Shared);
    auto handle = client->handle();
    handle.send(Ping{1});
    ASSERT_EQ(fake->workers().size(), 1u);
  }
  // The client, handle, shared state and connection are gone; the fake
  // worker outlives them and still holds the spawn sink.
  ASSERT_EQ(fake->spawn_records().size(), 1u);
  ASSERT_EQ(fake->workers().size(), 1u);
  ASSERT_EQ(fake->outputs().size(), 1u);
  fake->workers()[0]->push_output(graft::Envelope{0, "{\"count\":5}", 0, 0});
  ASSERT_EQ(fake->outputs().size(), 2u);
  EXPECT_EQ(fake->outputs()[1].envelope.payload, "{\"count\":5}");
}

// Label: behaviour-change — RED on base: a non-null connection whose send callback is unset throws std::bad_function_call; discriminating: send returns without effect.
TEST(ServiceTest, SendOverConnectionWithoutSendCallbackIsNoOp) {
  auto transport = std::make_shared<SendlessConnectionTransport>();
  auto client = graft::WorkerClient<CounterService>::create<Ping, Stop>(
      transport, graft::WorkerSharing::Shared);
  auto handle = client->handle();
  EXPECT_NO_THROW(handle.send(Ping{1}));
  EXPECT_EQ(transport->spawn_count, 1);
}

// Label: behaviour-change — RED on base: `accept` returns `void`, so `result.has_value()` does not compile; discriminating: a valid decode runs `update`, which pushes its `pong` through the injected sink, and returns an engaged `std::expected`.
TEST(ServiceTest, WorkerHostAcceptDecodesAndRunsUpdate) {
  std::vector<graft::Envelope> pushed;
  graft::WorkerHost<CounterService> host(
      graft::detail::build_variant_decoder<Ping, Stop>(), CounterService{},
      [&pushed](graft::Envelope output) { pushed.push_back(std::move(output)); });
  const auto result = host.accept(graft::Envelope{0, "{\"sequence\":3}", 1, 1});
  EXPECT_TRUE(result.has_value());
  ASSERT_EQ(pushed.size(), 1u);
  EXPECT_EQ(pushed[0].variant_index, 0u);
  EXPECT_EQ(pushed[0].payload, "{\"count\":3}");
}

// Label: behaviour-change — RED on base: `void` return does not compile and the old code echoes the undecodable payload as output; discriminating: no `push_output`, one `report_recoverable`, `std::unexpected` with the payload.
TEST(ServiceTest, WorkerHostAcceptRejectsBadPayloadWithoutPushingOutput) {
  std::vector<graft::Envelope> pushed;
  std::vector<graft::Failure> reported;
  graft::set_failure_callback([&reported](const graft::Failure& failure) {
    reported.push_back(failure);
  });
  struct FailureCallbackReset {
    ~FailureCallbackReset() { graft::reset_failure_callback(); }
  } failure_callback_reset;
  graft::WorkerHost<CounterService> host(
      graft::detail::build_variant_decoder<Ping, Stop>(), CounterService{},
      [&pushed](graft::Envelope output) { pushed.push_back(std::move(output)); });
  const auto result = host.accept(graft::Envelope{0, "{\"wrong\":1}", 1, 1});
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().payload(), "{\"wrong\":1}");
  EXPECT_TRUE(pushed.empty());
  ASSERT_EQ(reported.size(), 1u);
  EXPECT_FALSE(reported[0].is_fatal);
  EXPECT_EQ(reported[0].message, "worker message decode failed: {\"wrong\":1}");
}

// Label: behaviour-change — RED on base: `void` return does not compile and the old code echoes the payload; discriminating: no `push_output`, one `report_recoverable`, `std::unexpected`.
TEST(ServiceTest, WorkerHostAcceptRejectsOutOfRangeVariantIndexWithoutPushingOutput) {
  std::vector<graft::Envelope> pushed;
  std::vector<graft::Failure> reported;
  graft::set_failure_callback([&reported](const graft::Failure& failure) {
    reported.push_back(failure);
  });
  struct FailureCallbackReset {
    ~FailureCallbackReset() { graft::reset_failure_callback(); }
  } failure_callback_reset;
  graft::WorkerHost<CounterService> host(
      graft::detail::build_variant_decoder<Ping, Stop>(), CounterService{},
      [&pushed](graft::Envelope output) { pushed.push_back(std::move(output)); });
  const auto result = host.accept(graft::Envelope{9, "{}", 1, 1});
  ASSERT_FALSE(result.has_value());
  EXPECT_TRUE(pushed.empty());
  ASSERT_EQ(reported.size(), 1u);
  EXPECT_FALSE(reported[0].is_fatal);
  EXPECT_EQ(reported[0].message, "worker message decode failed: {}");
}

}  // namespace

// The client member functions live in src/transport.cpp; this
// instantiation pulls them in for the test worker service.
template class graft::WorkerClient<CounterService>;
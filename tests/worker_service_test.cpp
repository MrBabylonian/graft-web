#include <gtest/gtest.h>

#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "graft/worker_service.hpp"
#include "graft/worker_host.hpp"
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
  auto fake = std::make_shared<graft::FakeWorkerTransport>();
  fake->set_worker_builder(
      std::type_index(typeid(CounterService)),
      [](std::function<void(graft::Envelope)> on_output) {
        auto worker = std::make_unique<graft::FakeWorker>();
        worker->push_output = std::move(on_output);
        return worker;
      });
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
  auto fake = std::make_shared<graft::FakeWorkerTransport>();
  fake->set_worker_builder(
      std::type_index(typeid(CounterService)),
      [](std::function<void(graft::Envelope)> on_output) {
        auto worker = std::make_unique<graft::FakeWorker>();
        worker->push_output = std::move(on_output);
        return worker;
      });
  auto client = graft::WorkerClient<CounterService>::create<Ping, Stop>(fake, graft::WorkerSharing::Shared);

  auto first = client->handle();
  auto second = client->handle();
  first.send(Ping{1});
  second.send(Ping{2});

  EXPECT_EQ(fake->spawn_records().size(), 1u);
  EXPECT_EQ(fake->spawn_records()[0].second, graft::WorkerSharing::Shared);
}

TEST(ServiceTest, DedicatedModeSpawnsOneWorkerPerClient) {
  auto fake = std::make_shared<graft::FakeWorkerTransport>();
  fake->set_worker_builder(
      std::type_index(typeid(CounterService)),
      [](std::function<void(graft::Envelope)> on_output) {
        auto worker = std::make_unique<graft::FakeWorker>();
        worker->push_output = std::move(on_output);
        return worker;
      });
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
  auto fake = std::make_shared<graft::FakeWorkerTransport>();
  fake->set_worker_builder(
      std::type_index(typeid(CounterService)),
      [](std::function<void(graft::Envelope)> on_output) {
        auto worker = std::make_unique<graft::FakeWorker>();
        worker->push_output = std::move(on_output);
        return worker;
      });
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
  auto fake = std::make_shared<graft::FakeWorkerTransport>();
  fake->set_worker_builder(
      std::type_index(typeid(CounterService)),
      [](std::function<void(graft::Envelope)> on_output) {
        auto worker = std::make_unique<graft::FakeWorker>();
        worker->push_output = std::move(on_output);
        return worker;
      });
  auto client = graft::WorkerClient<CounterService>::create<Ping, Stop>(fake, graft::WorkerSharing::Shared);
  fake->set_routing(client->shared_state());
  auto handle = client->handle();

  std::vector<std::pair<std::uint64_t, graft::Envelope>> delivered;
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

TEST(ServiceTest, LastClientDropTerminatesTheWorker) {
  auto fake = std::make_shared<graft::FakeWorkerTransport>();
  fake->set_worker_builder(
      std::type_index(typeid(CounterService)),
      [](std::function<void(graft::Envelope)> on_output) {
        auto worker = std::make_unique<graft::FakeWorker>();
        worker->push_output = std::move(on_output);
        return worker;
      });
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

}  // namespace

// The client member functions live in src/transport.cpp; this
// instantiation pulls them in for the test worker service.
template class graft::WorkerClient<CounterService>;
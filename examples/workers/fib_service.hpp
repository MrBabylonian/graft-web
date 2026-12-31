#pragma once

#include <charconv>
#include <expected>
#include <functional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>

#include "graft/transport.hpp"
#include "graft/worker_service.hpp"

// The shared Fibonacci worker service: FibRequest asks for fib(n), and
// FibResult carries the computed value back to every client.

namespace fib_service_detail {

// Decodes the canonical {"<key>":N} payload for one integer field. The
// slice between the key marker and the closing brace must be a complete
// base-10 integer: trailing or extra characters, fractions and
// non-numeric text reject with the offending payload. Negative values
// reject too, because fib would recurse toward negative infinity.
inline std::expected<int, graft::DecodeError> decode_integer_field(const std::string& json,
                                                                  std::string_view key) {
  const std::string marker = "{\"" + std::string(key) + "\":";
  if (!json.starts_with(marker) || !json.ends_with('}')) {
    return std::unexpected{graft::DecodeError{json}};
  }
  const std::string_view digits =
      std::string_view{json}.substr(marker.size(), json.size() - marker.size() - 1);
  if (digits.empty() || digits.front() == '-') {
    return std::unexpected{graft::DecodeError{json}};
  }
  int value = 0;
  const char* const digits_end = digits.data() + digits.size();
  const auto parsed = std::from_chars(digits.data(), digits_end, value);
  if (parsed.ec != std::errc{} || parsed.ptr != digits_end) {
    return std::unexpected{graft::DecodeError{json}};
  }
  return value;
}

inline std::string encode_integer_field(std::string_view key, int value) {
  return "{\"" + std::string(key) + "\":" + std::to_string(value) + "}";
}

}  // namespace fib_service_detail

struct FibRequest {
  int n{0};

  struct Codec {
    static std::string encode_message(const FibRequest& message) {
      return fib_service_detail::encode_integer_field("n", message.n);
    }

    static std::expected<FibRequest, graft::DecodeError> decode_message(const std::string& json) {
      auto value = fib_service_detail::decode_integer_field(json, "n");
      if (!value) {
        return std::unexpected{value.error()};
      }
      return FibRequest{*value};
    }
  };

  static constexpr Codec& codec() {
    static Codec instance;
    return instance;
  }
};

struct FibResult {
  int value{0};

  struct Codec {
    static std::string encode_message(const FibResult& message) {
      return fib_service_detail::encode_integer_field("value", message.value);
    }

    static std::expected<FibResult, graft::DecodeError> decode_message(const std::string& json) {
      auto value = fib_service_detail::decode_integer_field(json, "value");
      if (!value) {
        return std::unexpected{value.error()};
      }
      return FibResult{*value};
    }
  };

  static constexpr Codec& codec() {
    static Codec instance;
    return instance;
  }
};

class FibonacciService {
 public:
  using Message = std::variant<FibRequest, FibResult>;

  void update(Message message) {
    std::visit(
        [this](const auto& alternative) {
          using MessageType = std::decay_t<decltype(alternative)>;
          if constexpr (std::is_same_v<MessageType, FibRequest>) {
            if (!push_output_) {
              return;
            }
            const int value = fib(alternative.n);
            push_output_(graft::Envelope{
                graft::detail::message_variant_index<FibResult, Message>,
                FibResult::codec().encode_message(FibResult{value}), 0, 0});
          } else if constexpr (std::is_same_v<MessageType, FibResult>) {
            // Results from the worker need no reply.
          }
        },
        message);
  }

  void set_output_sink(std::function<void(graft::Envelope)> sink) {
    push_output_ = std::move(sink);
  }

  static void register_worker_module() {}

 private:
  // Naive recursion: fib(44) = 701408733 blocks the worker thread long
  // enough for the page to show heartbeats while the result is pending.
  static int fib(int n) {
    if (n == 0) {
      return 0;
    }
    if (n == 1) {
      return 1;
    }
    return fib(n - 1) + fib(n - 2);
  }

  std::function<void(graft::Envelope)> push_output_;
};

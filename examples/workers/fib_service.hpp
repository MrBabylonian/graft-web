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

// The shared Fibonacci worker service: FibRequest asks for fib(value),
// and FibResult carries the computed value back to every client.

namespace FibServiceDetail {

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

}  // namespace FibServiceDetail

struct FibRequest {
  int value{0};

  struct Codec {
    static std::string encode_message(const FibRequest& message) {
      return FibServiceDetail::encode_integer_field("n", message.value);
    }

    static std::expected<FibRequest, graft::DecodeError> decode_message(const std::string& json) {
      auto decoded = FibServiceDetail::decode_integer_field(json, "n");
      if (!decoded) {
        return std::unexpected{decoded.error()};
      }
      return FibRequest{*decoded};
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
      return FibServiceDetail::encode_integer_field("value", message.value);
    }

    static std::expected<FibResult, graft::DecodeError> decode_message(const std::string& json) {
      auto decoded = FibServiceDetail::decode_integer_field(json, "value");
      if (!decoded) {
        return std::unexpected{decoded.error()};
      }
      return FibResult{*decoded};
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
            const int result = fib(alternative.value);
            // Without an installed sink the computed result is dropped.
            if (!push_output_) {
              return;
            }
            push_output_(graft::Envelope{
                graft::detail::message_variant_index<FibResult, Message>,
                FibResult::codec().encode_message(FibResult{result}), 0, 0});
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
  static int fib(int index) {
    if (index == 0) {
      return 0;
    }
    if (index == 1) {
      return 1;
    }
    return fib(index - 1) + fib(index - 2);
  }

  std::function<void(graft::Envelope)> push_output_;
};

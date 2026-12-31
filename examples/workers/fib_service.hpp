#pragma once

#include <expected>
#include <exception>
#include <functional>
#include <string>
#include <utility>
#include <variant>

#include "graft/worker_service.hpp"

// The shared Fibonacci worker service: FibRequest asks for fib(n), and
// FibResult carries the computed value back to every client.

struct FibRequest {
  int n{0};

  struct Codec {
    static std::string encode_message(const FibRequest& message) {
      return "{\"n\":" + std::to_string(message.n) + "}";
    }

    static std::expected<FibRequest, graft::DecodeError> decode_message(const std::string& json) {
      const std::string marker = "\"n\":";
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
        return FibRequest{std::stoi(json.substr(digits_start, digits_end - digits_start))};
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

struct FibResult {
  int value{0};

  struct Codec {
    static std::string encode_message(const FibResult& message) {
      return "{\"value\":" + std::to_string(message.value) + "}";
    }

    static std::expected<FibResult, graft::DecodeError> decode_message(const std::string& json) {
      const std::string marker = "\"value\":";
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
        return FibResult{std::stoi(json.substr(digits_start, digits_end - digits_start))};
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

class FibonacciService {
 public:
  using Message = std::variant<FibRequest, FibResult>;

  void update(Message message) {
    if (const auto* request = std::get_if<FibRequest>(&message)) {
      if (push_output_) {
        const int value = fib(request->n);
        push_output_(graft::Envelope{
            1, FibResult::codec().encode_message(FibResult{value}), 0, 0});
      }
    }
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

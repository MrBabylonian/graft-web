#include "graft/failure_reporter.hpp"

#include <cstdio>
#include <cstdlib>
#include <exception>
#include <utility>

#ifdef __EMSCRIPTEN__
#include <emscripten/console.h>
#endif

namespace graft {

namespace {

Failure describe_failure() noexcept {
  try {
    if (const std::exception_ptr failure = std::current_exception(); failure != nullptr) {
      std::rethrow_exception(failure);
    }
  } catch (const std::exception& error) {
    return Failure{error.what()};
  } catch (...) {
    return Failure{"an exception of an unknown type"};
  }
  return Failure{"terminate was called with no active exception"};
}

void write_default_report(const Failure& failure) {
  const std::string line =
      (failure.is_fatal ? "graft failure: " : "graft error: ") + failure.message;
#ifdef __EMSCRIPTEN__
  emscripten_console_error(line.c_str());
#else
  std::fprintf(stderr, "%s\n", line.c_str());
#endif
}

void terminate_through_shared_reporter() {
  FailureReporter::shared().report();
  std::abort();
}

}  // namespace

void FailureReporter::set_callback(FailureCallback callback) {
  callback_ = std::move(callback);
  std::set_terminate(terminate_through_shared_reporter);
}

void FailureReporter::reset() noexcept { callback_ = nullptr; }

void FailureReporter::install_default() {
  if (!callback_) {
    callback_ = write_default_report;
  }
  std::set_terminate(terminate_through_shared_reporter);
}

void FailureReporter::report() noexcept { report(describe_failure()); }

void FailureReporter::report_recoverable(std::string message) noexcept {
  report(Failure{.message = std::move(message), .is_fatal = false});
}

void FailureReporter::report(const Failure& failure) noexcept {
  if (!callback_) {
    write_default_report(failure);
    return;
  }
  try {
    callback_(failure);
  } catch (...) {
    // The failure being reported matters more than the callback's own.
  }
}

FailureReporter& FailureReporter::shared() {
  static FailureReporter reporter;
  return reporter;
}

void set_failure_callback(FailureCallback callback) {
  FailureReporter::shared().set_callback(std::move(callback));
}

void reset_failure_callback() { FailureReporter::shared().reset(); }

}  // namespace graft

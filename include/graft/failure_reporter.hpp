#pragma once

#include <concepts>
#include <cstdlib>
#include <functional>
#include <utility>
#include <string>

namespace graft {

// What a fatal failure left behind: the message of the exception that
// escaped, or a description of the terminate call that had none.
struct Failure {
  std::string message;
  // False for a failure the framework detected and carried on from.
  bool is_fatal{true};
};

using FailureCallback = std::function<void(const Failure&)>;

// In a wasm build an exception that leaves main(), a first mount
// included, reaches the page as a JS error instead.
//
// Decides how a fatal failure is reported. The terminate handler it
// installs calls report() and then aborts, so an uncaught exception
// or a direct std::terminate reaches the callback first. Without a custom
// callback the default one writes the message to standard error (the
// browser console in a wasm build).
class FailureReporter {
 public:
  // Replaces the callback, and keeps install_default from replacing it.
  void set_callback(FailureCallback callback);

  // Clears the installed callback back to none; report() then falls back
  // to the default report. The terminate handler stays installed.
  void reset() noexcept;

  // Makes this object's handler the process terminate handler, and
  // sets the default callback unless a callback is already set. Mounting an
  // app calls it on the shared instance.
  void install_default();

  // Runs the callback for the failure in flight; call it from the catch
  // block that handles the exception, or with none active. Never
  // throws, so a failing callback cannot hide the original failure.
  void report() noexcept;

  // Runs the callback for a failure the framework detected itself, one
  // with no caller to return it to. The program carries on, and
  // failure.is_fatal says so.
  void report(const Failure& failure) noexcept;

  // report() for such a failure, from its message.
  void report_recoverable(std::string message) noexcept;

  // The instance behind set_failure_callback and the terminate handler.
  [[nodiscard]] static FailureReporter& shared();

 private:
  FailureCallback callback_;
};

// Runs work the browser calls straight into, where nothing above is
// C++: an exception that escapes it goes to the shared callback, and the
// program calls abort. A JavaScript error is not a C++ exception: it
// passes through to the page with its message, so this must not be
// noexcept.
template <std::invocable Work>
void run_or_abort(Work&& work) {
  try {
    std::forward<Work>(work)();
  } catch (...) {
    FailureReporter::shared().report();
    std::abort();
  }
}

// Reports fatal failures through callback instead of the default callback,
// including for apps mounted afterwards.
void set_failure_callback(FailureCallback callback);

// Clears a callback installed by set_failure_callback, restoring the
// default report.
void reset_failure_callback();

}  // namespace graft

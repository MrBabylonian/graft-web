#include "graft/fetch_browser.hpp"

#include <emscripten/emscripten.h>
#include <emscripten/val.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

#include "graft/failure_reporter.hpp"

namespace graft {

namespace {

// The single browser source: function-local static so it lives for the
// duration of the program and is never destroyed or replaced.
BrowserPromiseSource& browser_source() {
  static BrowserPromiseSource source;
  return source;
}

// Rebuilds a JS string from the Emval handle passed across the bridge.
std::string take_emval_string(std::int32_t handle) {
  return emscripten::val::take_ownership(
             reinterpret_cast<emscripten::EM_VAL>(static_cast<uintptr_t>(handle)))
      .as<std::string>();
}

}  // namespace

void BrowserPromiseSource::track(std::string_view url, FetchPromise& promise) {
  const int slot = next_slot_++;
  slots_[slot] = &promise;
  const std::string url_string{url};
  // The try wraps both awaits, so a synchronous throw from fetch() or
  // response.text() lands in the same reject path as a rejection.
  EM_ASM({
    const slot = arguments[0];
    const url = UTF8ToString(arguments[1]);
    (async () => {
      try {
        const response = await fetch(url);
        const body = await response.text();
        Module._graft_fetch_resolve(slot, Emval.toHandle(body), response.status);
      } catch (error) {
        Module._graft_fetch_reject(
            slot, Emval.toHandle(String(error && error.message ? error.message : error)));
      }
    })();
  }, slot, url_string.c_str());
}

void BrowserPromiseSource::untrack(FetchPromise& promise) {
  std::erase_if(slots_, [&promise](const auto& slot_entry) {
    return slot_entry.second == &promise;
  });
}

bool install_browser_fetch() {
  static bool installed = false;
  if (installed) {
    return false;
  }
  installed = true;
  set_fetch_promise_source(browser_source());
  return true;
}

}  // namespace graft

extern "C" {

// Called from the async bridge with the slot, the body's Emval handle
// and the response status. The handle is owned before the slot lookup,
// so a response for an absent slot releases it and delivers nothing.
EMSCRIPTEN_KEEPALIVE
void graft_fetch_resolve(std::int32_t slot, std::int32_t body_handle, std::int32_t status) {
  graft::run_or_abort([slot, body_handle, status] {
    std::string body = graft::take_emval_string(body_handle);
    auto& slots = graft::browser_source().slots_;
    const auto slot_it = slots.find(slot);
    if (slot_it == slots.end()) {
      return;
    }
    graft::FetchPromise* promise = slot_it->second;
    slots.erase(slot_it);
    promise->settle(graft::FetchResponse{std::move(body), status});
  });
}

// Called from the async bridge with the slot and the rejection
// message's Emval handle. The handle is owned before the slot lookup,
// so a rejection for an absent slot releases it and delivers nothing.
EMSCRIPTEN_KEEPALIVE
void graft_fetch_reject(std::int32_t slot, std::int32_t message_handle) {
  graft::run_or_abort([slot, message_handle] {
    std::string message = graft::take_emval_string(message_handle);
    auto& slots = graft::browser_source().slots_;
    const auto slot_it = slots.find(slot);
    if (slot_it == slots.end()) {
      return;
    }
    graft::FetchPromise* promise = slot_it->second;
    slots.erase(slot_it);
    promise->fail(std::move(message));
  });
}

}  // extern "C"

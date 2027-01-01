#include "graft/fetch_browser.hpp"

#include <emscripten/emscripten.h>
#include <emscripten/val.h>

#include <algorithm>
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

// Owns an Emval handle passed across the bridge and releases it when
// the returned value leaves scope.
emscripten::val take_emval_value(std::int32_t handle) {
  return emscripten::val::take_ownership(
      reinterpret_cast<emscripten::EM_VAL>(static_cast<uintptr_t>(handle)));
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

FetchPromise* BrowserPromiseSource::take_slot(int slot) {
  const auto slot_it = slots_.find(slot);
  if (slot_it == slots_.end()) {
    return nullptr;
  }
  FetchPromise* promise = slot_it->second;
  slots_.erase(slot_it);
  return promise;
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
// and the response status. The handle is owned before the slot lookup
// and released on return; the body is decoded only when the slot exists.
EMSCRIPTEN_KEEPALIVE
void graft_fetch_resolve(std::int32_t slot, std::int32_t body_handle, std::int32_t status) {
  graft::run_or_abort([slot, body_handle, status] {
    emscripten::val body_value = graft::take_emval_value(body_handle);
    graft::FetchPromise* promise = graft::browser_source().take_slot(slot);
    if (promise == nullptr) {
      return;
    }
    std::string body = body_value.as<std::string>();
    promise->settle(graft::FetchResponse{std::move(body), status});
  });
}

// Called from the async bridge with the slot and the rejection
// message's Emval handle. The handle is owned before the slot lookup
// and released on return; the message is decoded only when the slot
// exists.
EMSCRIPTEN_KEEPALIVE
void graft_fetch_reject(std::int32_t slot, std::int32_t message_handle) {
  graft::run_or_abort([slot, message_handle] {
    emscripten::val message_value = graft::take_emval_value(message_handle);
    graft::FetchPromise* promise = graft::browser_source().take_slot(slot);
    if (promise == nullptr) {
      return;
    }
    std::string message = message_value.as<std::string>();
    promise->fail(std::move(message));
  });
}

}  // extern "C"

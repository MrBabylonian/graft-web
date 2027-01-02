#pragma once

#include <cstdint>
#include <string_view>
#include <unordered_map>

#include "graft/fetch.hpp"

// The trampolines the browser fetch bridge calls into.
extern "C" {
void graft_fetch_resolve(std::int32_t slot, std::int32_t body_handle, std::int32_t status);
void graft_fetch_reject(std::int32_t slot, std::int32_t message_handle);
}

namespace graft {

// The browser promise source: every tracked fetch calls the browser's
// fetch(url) and settles the parked promise when the response resolves
// or the request rejects. One instance lives for the whole program.
class BrowserPromiseSource final : public PromiseSource {
 public:
  void track(std::string_view url, FetchPromise& promise) override;
  void untrack(FetchPromise& promise) override;

 private:
  // The exported trampolines erase and deliver parked slots directly.
  friend void ::graft_fetch_resolve(std::int32_t slot, std::int32_t body_handle,
                                    std::int32_t status);
  friend void ::graft_fetch_reject(std::int32_t slot, std::int32_t message_handle);

  // Removes and returns the parked promise for slot, or nullptr when
  // no promise is parked there.
  FetchPromise* take_slot(int slot);

  // Parked promises by slot; a slot is erased before it is settled or
  // failed, and numbering starts at one and never reuses a value.
  std::unordered_map<int, FetchPromise*> slots_;
  int next_slot_{1};
};

// Installs the browser promise source the first time it is called.
// Returns true on that first install and false on every later call,
// leaving the installed source in place. BrowserDom construction calls
// it, so a page that builds a BrowserDom needs no explicit call.
bool install_browser_fetch();

}  // namespace graft

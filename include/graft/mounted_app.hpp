#pragma once

#include <expected>
#include <optional>

#include "graft/dom.hpp"
#include "graft/error.hpp"
#include "graft/node.hpp"
#include "graft/render.hpp"

namespace graft {

// Owns one mounted app. The app lives in its host for as long as
// the handle does: destroying the handle, or dropping it, takes the
// app's nodes out of the host and releases its components. Keep the
// handle alive for the page's lifetime to keep the app running.
class MountedApp {
 public:
  // Empties the host, then mounts node in it.
  static std::expected<MountedApp, DomError> mount(Dom& dom, Node node, DomNodeId host);

  // Adopts the host's existing children, the server render of node,
  // instead of rebuilding them. A mismatch between the markup and
  // the tree is an error and leaves the host empty.
  static std::expected<MountedApp, DomError> hydrate(Dom& dom, Node node, DomNodeId host);

  MountedApp(const MountedApp&) = delete;
  MountedApp& operator=(const MountedApp&) = delete;
  MountedApp(MountedApp&& other) noexcept;
  MountedApp& operator=(MountedApp&& other) noexcept;
  ~MountedApp();

  // Reconciles the mounted app against a new root node.
  std::expected<void, DomError> update(Node next_node);

  // Takes the app's nodes out of its host and releases the app.
  // Reports an error when the app is already gone.
  std::expected<void, DomError> unmount();

  [[nodiscard]] bool is_mounted() const noexcept { return root_.has_value(); }

 private:
  explicit MountedApp(RenderRoot root) : root_{std::move(root)} {}

  std::optional<RenderRoot> root_;
};

}  // namespace graft

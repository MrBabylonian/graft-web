#include "graft/mounted_app.hpp"

#include <utility>

#include "graft/failure_reporter.hpp"

namespace graft {

namespace {

DomError not_mounted_error() {
  return DomError{DomErrorKind::NotMounted, "app is not mounted"};
}

}  // namespace

std::expected<MountedApp, DomError> MountedApp::mount(Dom& dom, Node node, DomNodeId host) {
  FailureReporter::shared().install_default();
  if (auto clear_result = remove_all_children(dom, host); !clear_result.has_value()) {
    return std::unexpected{clear_result.error()};
  }
  auto root_result = RenderRoot::create(dom, std::move(node), host);
  if (!root_result.has_value()) {
    return std::unexpected{root_result.error()};
  }
  return MountedApp{std::move(*root_result)};
}

std::expected<MountedApp, DomError> MountedApp::hydrate(Dom& dom, Node node, DomNodeId host) {
  FailureReporter::shared().install_default();
  auto root_result = RenderRoot::hydrate(dom, std::move(node), host);
  if (!root_result.has_value()) {
    return std::unexpected{root_result.error()};
  }
  return MountedApp{std::move(*root_result)};
}

MountedApp::MountedApp(MountedApp&& other) noexcept : root_{std::move(other.root_)} {
  other.root_.reset();
}

MountedApp& MountedApp::operator=(MountedApp&& other) noexcept {
  if (this != &other) {
    // The replaced app goes; if part of it is already gone from the
    // host there is nothing to do about that here.
    (void)unmount();
    root_ = std::move(other.root_);
    other.root_.reset();
  }
  return *this;
}

MountedApp::~MountedApp() {
  // A destructor has nowhere to report to, and a handle that is not
  // mounted answers with an error by design.
  (void)unmount();
}

std::expected<void, DomError> MountedApp::update(Node next_node) {
  if (!root_.has_value()) {
    return std::unexpected{not_mounted_error()};
  }
  auto update_result = root_->update(std::move(next_node));
  if (!update_result.has_value()) {
    return std::unexpected{update_result.error()};
  }
  return {};
}

std::expected<void, DomError> MountedApp::unmount() {
  if (!root_.has_value()) {
    return std::unexpected{not_mounted_error()};
  }
  auto remove_result = root_->remove();
  root_.reset();
  return remove_result;
}

}  // namespace graft

#pragma once

#include <expected>
#include <optional>
#include <string>
#include <utility>

#include "fake_dom.hpp"
#include "graft/reconciler.hpp"

namespace graft::test {

// A tree mounted into a fresh <main>.
struct Mounted {
  explicit Mounted(Node tree) : reconciler(dom) {
    parent = *dom.create_element("main", std::nullopt);
    mount_result = reconciler.mount(std::move(tree), parent);
  }

  std::string html() const { return dom.describe(parent); }

  FakeDom dom;
  DomNodeId parent;
  Reconciler reconciler;
  std::expected<DomNodeId, DomError> mount_result;
};

}  // namespace graft::test

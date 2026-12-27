#pragma once

#include <string>
#include <vector>

#include "graft/reconciler.hpp"
#include "graft/hydration_markers.hpp"

namespace graft {

struct Reconciler::HydrationCursor {
  std::vector<DomChild> children;
  std::size_t next{0};

  // Comments are markup the renderer left between nodes; they are
  // never part of the tree being adopted, except the ones that
  // delimit a Suspense boundary.
  const DomChild* peek() {
    while (next < children.size() && children[next].kind == DomChildKind::Comment &&
           !is_suspense_marker(children[next].text_content)) {
      ++next;
    }
    return next < children.size() ? &children[next] : nullptr;
  }

  const DomChild* take() {
    const DomChild* child = peek();
    if (child != nullptr) {
      ++next;
    }
    return child;
  }

  bool exhausted() { return peek() == nullptr; }
};

inline DomError hydration_mismatch(const std::string& expected, const DomChild* found) {
  std::string description = "nothing";
  if (found != nullptr) {
    switch (found->kind) {
      case DomChildKind::Element:
        description = "<" + found->tag_name + ">";
        break;
      case DomChildKind::Text:
        description = "text";
        break;
      case DomChildKind::Comment:
        description = "a comment";
        break;
    }
  }
  return DomError{DomErrorKind::HydrationMismatch,
                  "hydration expected " + expected + " but the markup has " + description};
}

}  // namespace graft

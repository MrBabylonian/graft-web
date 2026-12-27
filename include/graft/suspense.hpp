#pragma once

#include "graft/node.hpp"
#include "graft/scope.hpp"
#include "graft/pending_work.hpp"

namespace graft {

// Puts the component being rendered behind the pending work and
// returns the (empty) node to render meanwhile:
//
//   if (!pending_work.is_complete()) { return suspend(pending_work); }
//
// The nearest Suspense boundary above the component shows its
// fallback until all pending work below it is complete. The component
// re-renders when its pending work is complete. A component outside any
// boundary, or one rendered as a boundary's fallback, cannot
// suspend; mounting it fails with DomErrorKind::InvalidSuspend.
// Passing work that is already complete fails the same way.
inline Node suspend(const PendingWork& pending_work) {
  ComponentScope::current().suspend(pending_work);
  return Node{FragmentNode{}};
}

}  // namespace graft

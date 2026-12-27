#pragma once

#include <string_view>

namespace graft {

// The comment data the server renderer puts around a Suspense
// boundary, and hydration looks for. A boundary opens with the
// content marker when the server rendered its children and with the
// fallback marker when it rendered the fallback; the end marker
// closes either.
inline constexpr std::string_view SUSPENSE_CONTENT_MARKER = "graft:suspense";
inline constexpr std::string_view SUSPENSE_FALLBACK_MARKER = "graft:suspense-fallback";
inline constexpr std::string_view SUSPENSE_END_MARKER = "/graft:suspense";

[[nodiscard]] constexpr bool is_suspense_marker(std::string_view comment_data) noexcept {
  return comment_data == SUSPENSE_CONTENT_MARKER || comment_data == SUSPENSE_FALLBACK_MARKER ||
         comment_data == SUSPENSE_END_MARKER;
}

}  // namespace graft

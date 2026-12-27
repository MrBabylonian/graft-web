#pragma once

#include <algorithm>
#include <cctype>
#include <optional>
#include <string>
#include <string_view>

// What an HTML parser does with particular elements. The server
// renderer and the reconciler both have to agree with it.
namespace graft {

inline constexpr std::string_view HTML_NAMESPACE = "http://www.w3.org/1999/xhtml";
inline constexpr std::string_view SVG_NAMESPACE = "http://www.w3.org/2000/svg";
inline constexpr std::string_view MATHML_NAMESPACE = "http://www.w3.org/1998/Math/MathML";

// Tag names match whatever their case, as they do for a parser.
[[nodiscard]] inline bool is_tag(std::string_view tag_name, std::string_view expected) {
  return std::ranges::equal(tag_name, expected, [](unsigned char left, unsigned char right) {
    return std::tolower(left) == std::tolower(right);
  });
}

[[nodiscard]] inline bool is_html_namespace(const std::optional<std::string>& element_namespace) {
  return !element_namespace.has_value() || *element_namespace == HTML_NAMESPACE;
}

// The namespace of an element: the one it declares, else the one an
// svg or math tag opens by itself, as it does for a parser, else the
// one it inherits.
[[nodiscard]] inline std::optional<std::string> resolve_namespace(
    std::string_view tag_name, const std::optional<std::string>& declared,
    const std::optional<std::string>& inherited) {
  if (declared.has_value()) {
    return declared;
  }
  if (is_tag(tag_name, "svg")) {
    return std::string{SVG_NAMESPACE};
  }
  if (is_tag(tag_name, "math")) {
    return std::string{MATHML_NAMESPACE};
  }
  return inherited;
}

// The namespace an element hands to descendants that declare none:
// SVG and MathML reach their whole subtree, except below SVG's
// foreignObject, whose content is HTML again.
[[nodiscard]] inline std::optional<std::string> namespace_for_children(
    std::string_view tag_name, const std::optional<std::string>& element_namespace) {
  // foreignObject goes back to HTML in svg only; MathML has no such
  // element.
  if ((is_tag(tag_name, "foreignObject") && element_namespace == SVG_NAMESPACE) ||
      (element_namespace != SVG_NAMESPACE && element_namespace != MATHML_NAMESPACE)) {
    return std::nullopt;
  }
  return element_namespace;
}

// script and style: the parser decodes no entities inside them.
[[nodiscard]] inline bool is_raw_text_element(
    std::string_view tag_name, const std::optional<std::string>& element_namespace) {
  return is_html_namespace(element_namespace) && (is_tag(tag_name, "script") || is_tag(tag_name, "style"));
}

// A textarea shows its content and ignores a value attribute, so the
// value is written as content and set on the live control.
[[nodiscard]] inline bool takes_value_as_content(
    std::string_view tag_name, const std::optional<std::string>& element_namespace) {
  return is_html_namespace(element_namespace) && is_tag(tag_name, "textarea");
}

// script, style, textarea and title hold one run of text: a comment
// written inside them would be part of it.
[[nodiscard]] inline bool is_text_only_element(
    std::string_view tag_name, const std::optional<std::string>& element_namespace) {
  return is_raw_text_element(tag_name, element_namespace) ||
         (is_html_namespace(element_namespace) &&
          (is_tag(tag_name, "textarea") || is_tag(tag_name, "title")));
}

}  // namespace graft

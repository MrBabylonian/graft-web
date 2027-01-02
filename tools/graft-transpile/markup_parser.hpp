#pragma once

#include <cstddef>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

#include "graft/error.hpp"

namespace graft::transpile {

// A directive name recognised at a node start and the offset just past
// its name.
struct DirectiveMatch {
  std::string_view name;
  std::size_t end{0};
};

// True for the directive names recognised at a node start.
[[nodiscard]] bool is_known_directive_name(std::string_view name);

// Parses the inner text of one @markup{...} block and emits one
// builder chain. source_offset is the 0-based byte offset of
// markup.front() in the original source, used in error messages.
class MarkupParser {
 public:
  MarkupParser(std::string_view markup, std::size_t source_offset);

  std::expected<std::string, TranspileError> parse() const;

 private:
  struct AttributeValue {
    bool is_expression{false};
    std::string string_value;
    std::string expression;
  };

  struct ParsedAttribute {
    std::string_view name;
    std::size_t attribute_start{0};
    bool has_value{false};
    AttributeValue value;
  };

  struct AttributeList {
    std::vector<ParsedAttribute> attributes;
    bool self_closing{false};
  };

  // When stop_text_at_closing_brace is true, a '}' at this node's
  // position ends the enclosing directive body instead of becoming
  // text. Only the directive body's top level sets it.
  [[nodiscard]] std::expected<std::string, TranspileError> parse_node(
      std::string_view foreign_namespace, std::size_t depth,
      bool stop_text_at_closing_brace = false) const;
  [[nodiscard]] std::expected<std::string, TranspileError> parse_element(std::string_view foreign_namespace,
                                                                          std::size_t depth) const;
  [[nodiscard]] std::expected<std::string, TranspileError> parse_directive(
      std::string_view foreign_namespace, std::size_t depth, DirectiveMatch directive) const;
  // Rejects an @else that follows the current position only after a
  // comment (whitespace alone has already been consumed by the
  // caller): such an @else would otherwise be parsed as a text run
  // instead of an error.
  [[nodiscard]] std::expected<void, TranspileError> reject_comment_separated_else() const;
  [[nodiscard]] std::expected<std::string, TranspileError> parse_parenthesized_header(
      std::string_view directive_name) const;
  [[nodiscard]] std::expected<std::string, TranspileError> parse_named_directive_argument(
      std::string_view directive_name, std::string_view argument_name) const;
  [[nodiscard]] std::expected<std::vector<std::string>, TranspileError> parse_directive_body(
      std::string_view foreign_namespace, std::size_t depth, std::size_t directive_start) const;
  [[nodiscard]] static std::string directive_body_node(const std::vector<std::string>& children);
  [[nodiscard]] std::expected<std::string, TranspileError> parse_dom_element(
      std::string_view tag_name, std::string_view foreign_namespace, std::size_t depth,
      std::size_t element_start) const;
  [[nodiscard]] std::expected<std::string, TranspileError> parse_component(
      std::string_view tag_name, std::string_view foreign_namespace, std::size_t depth,
      std::size_t element_start) const;
  [[nodiscard]] std::expected<std::string, TranspileError> parse_provide(
      std::string_view foreign_namespace, std::size_t depth, std::size_t element_start) const;
  [[nodiscard]] std::expected<AttributeList, TranspileError> parse_attribute_list(
      std::size_t element_start) const;
  [[nodiscard]] std::expected<void, TranspileError> require_expression_attribute(
      const ParsedAttribute& parsed, TranspileErrorKind kind, std::string message) const;
  [[nodiscard]] std::expected<std::string, TranspileError> emit_dom_attribute(
      const ParsedAttribute& parsed) const;
  [[nodiscard]] std::expected<std::vector<std::string>, TranspileError> parse_children_if_open(
      std::string_view tag_name, std::string_view foreign_namespace, std::size_t depth, std::size_t element_start,
      bool self_closing) const;
  std::string_view scan_name() const;
  [[nodiscard]] std::expected<std::string_view, TranspileError> parse_attribute_name() const;
  [[nodiscard]] std::expected<AttributeValue, TranspileError> parse_attribute_value(
      std::size_t element_start) const;
  [[nodiscard]] std::expected<std::string, TranspileError> parse_expression() const;
  [[nodiscard]] std::string escape_text(std::string_view text) const;
  [[nodiscard]] std::size_t absolute_offset(std::size_t position) const;
  [[nodiscard]] std::unexpected<TranspileError> make_error(TranspileErrorKind kind,
                                                            std::size_t position,
                                                            std::string message) const;
  void skip_whitespace() const;

  std::string_view markup_;
  std::size_t source_offset_;
  mutable std::size_t cursor_{0};
};

}  // namespace graft::transpile

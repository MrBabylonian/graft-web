#include "transpiler.hpp"

#include <optional>
#include <vector>

#include "digit_separator.hpp"
#include "graft/error.hpp"
#include "markup_parser.hpp"

namespace graft::transpile {
namespace {

std::size_t skip_quoted_literal(std::string_view source, std::size_t start, char quote) {
  std::size_t index = start + 1;
  while (index < source.size()) {
    if (source[index] == '\\' && index + 1 < source.size()) {
      index += 2;
      continue;
    }
    if (source[index] == quote) {
      return index + 1;
    }
    ++index;
  }
  return source.size();
}

std::size_t skip_line_comment(std::string_view source, std::size_t start) {
  const std::size_t newline = source.find('\n', start);
  return newline == std::string_view::npos ? source.size() : newline;
}

std::size_t skip_block_comment(std::string_view source, std::size_t start) {
  const std::size_t closing = source.find("*/", start + 2);
  return closing == std::string_view::npos ? source.size() : closing + 2;
}

// End index (past the literal or comment) when index starts a
// quoted literal or a comment, std::nullopt otherwise.
std::optional<std::size_t> skip_literal_or_comment(std::string_view source, std::size_t index) {
  const char current = source[index];
  if (current == '"' || (current == '\'' && !is_digit_separator(source, index))) {
    return skip_quoted_literal(source, index, current);
  }
  if (current == '/' && index + 1 < source.size() && source[index + 1] == '/') {
    return skip_line_comment(source, index);
  }
  if (current == '/' && index + 1 < source.size() && source[index + 1] == '*') {
    return skip_block_comment(source, index);
  }
  return std::nullopt;
}

bool is_identifier_character(char character) {
  return (character >= 'A' && character <= 'Z') || (character >= 'a' && character <= 'z') ||
         (character >= '0' && character <= '9') || character == '_';
}

std::unexpected<TranspileError> make_error(TranspileErrorKind kind, std::size_t position,
                                           std::string message) {
  message += " at byte offset " + std::to_string(position);
  return std::unexpected<TranspileError>{TranspileError{kind, std::move(message)}};
}

// Skips a quoted literal starting at start. Returns false and sets
// end to source.size() when no closing quote is found.
bool skip_quoted_literal_checked(std::string_view source, std::size_t start, char quote,
                                 std::size_t& end) {
  std::size_t index = start + 1;
  while (index < source.size()) {
    if (source[index] == '\\' && index + 1 < source.size()) {
      index += 2;
      continue;
    }
    if (source[index] == quote) {
      end = index + 1;
      return true;
    }
    ++index;
  }
  end = source.size();
  return false;
}

enum class BlockScanState { Markup, Tag, Expression };

constexpr std::string_view BLOCK_MARKER = "@markup";

enum class TagPhase { Name, AfterName, Attributes, Type };

bool is_name_character(char character) {
  return (character >= 'A' && character <= 'Z') || (character >= 'a' && character <= 'z') ||
         (character >= '0' && character <= '9') || character == '_' || character == '-';
}

bool is_whitespace_character(char character) {
  return character == ' ' || character == '\t' || character == '\n' || character == '\r';
}

std::optional<std::size_t> match_known_directive(std::string_view source, std::size_t position) {
  if (position >= source.size() || source[position] != '@') {
    return std::nullopt;
  }
  std::size_t end = position + 1;
  while (end < source.size() && is_identifier_character(source[end])) {
    ++end;
  }
  if (end == position + 1) {
    return std::nullopt;
  }
  if (!is_known_directive_name(source.substr(position + 1, end - position - 1))) {
    return std::nullopt;
  }
  return end;
}

std::expected<std::size_t, TranspileError> scan_directive_header(std::string_view source,
                                                                 std::size_t open_paren) {
  std::size_t index = open_paren + 1;
  int depth = 1;
  while (index < source.size()) {
    const char current = source[index];
    if (current == '"' || (current == '\'' && !is_digit_separator(source, index))) {
      std::size_t literal_end = source.size();
      if (!skip_quoted_literal_checked(source, index, current, literal_end)) {
        return make_error(current == '"' ? TranspileErrorKind::UnterminatedString
                                         : TranspileErrorKind::UnterminatedExpression,
                          current == '"' ? index : open_paren,
                          current == '"' ? "unterminated string literal"
                                         : "unterminated directive header");
      }
      index = literal_end;
      continue;
    }
    if (current == '/' && index + 1 < source.size() && source[index + 1] == '/') {
      index = skip_line_comment(source, index);
      continue;
    }
    if (current == '/' && index + 1 < source.size() && source[index + 1] == '*') {
      const std::size_t closing = source.find("*/", index + 2);
      if (closing == std::string_view::npos) {
        return make_error(TranspileErrorKind::UnterminatedExpression, open_paren,
                          "unterminated directive header");
      }
      index = closing + 2;
      continue;
    }
    if (current == '(') {
      ++depth;
    } else if (current == ')') {
      --depth;
      if (depth == 0) {
        return index + 1;
      }
    }
    ++index;
  }
  return make_error(TranspileErrorKind::UnterminatedExpression, open_paren,
                    "unterminated directive header");
}

// Finds the index just past the '}' that closes the @markup block whose
// opening brace is at brace_start. The scan is markup-aware: quotes
// and comment markers inside text are ordinary characters, and
// quoted literals and comments are only skipped inside tag attribute
// strings, directive headers and {expression} regions, where they are
// C++ code. A '}' closes a directive body only when no element inside
// that body is open, and closes the block only when no element or
// directive body is open, because the parser accepts '}' inside element
// text.
std::expected<std::size_t, TranspileError> find_block_end(std::string_view source,
                                                           std::size_t brace_start,
                                                           std::size_t block_start) {
  struct OpenDirectiveBody {
    int element_depth{0};
    std::size_t directive_start{0};
  };
  std::size_t index = brace_start + 1;
  BlockScanState state = BlockScanState::Markup;
  BlockScanState expression_return = BlockScanState::Markup;
  int expression_depth = 0;
  std::size_t expression_start = 0;
  int element_depth = 0;
  // Element depth where each open directive body started; a '}' closes
  // the innermost body only at that depth.
  std::vector<OpenDirectiveBody> open_directive_bodies;
  bool at_node_start = true;
  TagPhase tag_phase = TagPhase::Name;
  bool in_closing_tag = false;
  int type_depth = 0;
  while (index < source.size()) {
    const char current = source[index];
    if (state == BlockScanState::Markup) {
      if (is_whitespace_character(current)) {
        ++index;
        continue;
      }
      if (at_node_start && current == '@') {
        if (const auto directive_end = match_known_directive(source, index)) {
          const std::string_view directive_name =
              source.substr(index + 1, *directive_end - index - 1);
          std::size_t next_index = *directive_end;
          if (directive_name == "if" || directive_name == "for" || directive_name == "portal" ||
              directive_name == "suspense") {
            std::size_t header_start = next_index;
            while (header_start < source.size() && is_whitespace_character(source[header_start])) {
              ++header_start;
            }
            if (header_start < source.size() && source[header_start] == '(') {
              const auto header_end = scan_directive_header(source, header_start);
              if (!header_end.has_value()) {
                return std::unexpected<TranspileError>{header_end.error()};
              }
              next_index = *header_end;
            }
          }
          std::size_t body_start = next_index;
          while (body_start < source.size() && is_whitespace_character(source[body_start])) {
            ++body_start;
          }
          if (body_start < source.size() && source[body_start] == '{') {
            open_directive_bodies.push_back(
                OpenDirectiveBody{.element_depth = element_depth, .directive_start = index});
            at_node_start = true;
            index = body_start + 1;
            continue;
          }
          index = next_index;
          at_node_start = true;
          continue;
        }
      }
      if (current == '<') {
        state = BlockScanState::Tag;
        tag_phase = TagPhase::Name;
        type_depth = 0;
        at_node_start = false;
        if (index + 1 < source.size() && source[index + 1] == '/') {
          in_closing_tag = true;
          index += 2;
        } else {
          in_closing_tag = false;
          ++index;
        }
        continue;
      }
      if (current == '{') {
        state = BlockScanState::Expression;
        expression_return = BlockScanState::Markup;
        expression_depth = 1;
        expression_start = index;
        at_node_start = false;
        ++index;
        continue;
      }
      if (current == '}') {
        if (!open_directive_bodies.empty() &&
            element_depth == open_directive_bodies.back().element_depth) {
          open_directive_bodies.pop_back();
          at_node_start = true;
          ++index;
          continue;
        }
        if (element_depth == 0 && open_directive_bodies.empty()) {
          return index + 1;
        }
        at_node_start = false;
        ++index;
        continue;
      }
      at_node_start = false;
      ++index;
      continue;
    }
    if (state == BlockScanState::Tag) {
      if (tag_phase == TagPhase::Type) {
        if (current == '<') {
          ++type_depth;
        } else if (current == '>') {
          --type_depth;
          if (type_depth == 0) {
            tag_phase = TagPhase::Attributes;
          }
        }
        ++index;
        continue;
      }
      if (current == '"' && tag_phase == TagPhase::Attributes) {
        std::size_t end = source.size();
        if (!skip_quoted_literal_checked(source, index, '"', end)) {
          return make_error(TranspileErrorKind::UnterminatedString, index,
                            "unterminated string literal");
        }
        index = end;
        continue;
      }
      if (current == '{') {
        state = BlockScanState::Expression;
        expression_return = BlockScanState::Tag;
        expression_depth = 1;
        expression_start = index;
        tag_phase = TagPhase::Attributes;
        ++index;
        continue;
      }
      if (current == '/' && index + 1 < source.size() && source[index + 1] == '>') {
        // Self-closing tag: element depth does not change.
        state = BlockScanState::Markup;
        at_node_start = true;
        index += 2;
        continue;
      }
      if (current == '>') {
        if (in_closing_tag) {
          if (element_depth > 0) {
            --element_depth;
          }
        } else {
          ++element_depth;
        }
        state = BlockScanState::Markup;
        at_node_start = true;
        ++index;
        continue;
      }
      if (current == '}' && element_depth == 0) {
        return index + 1;
      }
      if (current == '<' && !in_closing_tag &&
          (tag_phase == TagPhase::Name || tag_phase == TagPhase::AfterName)) {
        tag_phase = TagPhase::Type;
        type_depth = 1;
        ++index;
        continue;
      }
      if (tag_phase == TagPhase::Name && is_whitespace_character(current)) {
        tag_phase = TagPhase::AfterName;
      } else if (tag_phase == TagPhase::AfterName && !is_whitespace_character(current)) {
        tag_phase = TagPhase::Attributes;
      } else if (tag_phase == TagPhase::Name && !is_name_character(current)) {
        tag_phase = TagPhase::Attributes;
      }
      ++index;
      continue;
    }
    // Expression: C++ code, so quoted literals and comments hide
    // braces that must not count.
    if (current == '"' || (current == '\'' && !is_digit_separator(source, index))) {
      std::size_t end = source.size();
      if (!skip_quoted_literal_checked(source, index, current, end)) {
        return make_error(current == '"' ? TranspileErrorKind::UnterminatedString
                                         : TranspileErrorKind::UnterminatedExpression,
                          current == '"' ? index : expression_start,
                          current == '"' ? "unterminated string literal"
                                         : "unterminated expression");
      }
      index = end;
      continue;
    }
    if (current == '/' && index + 1 < source.size() && source[index + 1] == '/') {
      index = skip_line_comment(source, index);
      continue;
    }
    if (current == '/' && index + 1 < source.size() && source[index + 1] == '*') {
      const std::size_t closing = source.find("*/", index + 2);
      if (closing == std::string_view::npos) {
        return make_error(TranspileErrorKind::UnterminatedExpression, expression_start,
                          "unterminated expression");
      }
      index = closing + 2;
      continue;
    }
    if (current == '{') {
      ++expression_depth;
    } else if (current == '}') {
      --expression_depth;
      if (expression_depth == 0) {
        state = expression_return;
        if (state == BlockScanState::Markup) {
          at_node_start = true;
        }
      }
    }
    ++index;
  }
  if (state == BlockScanState::Expression) {
    return make_error(TranspileErrorKind::UnterminatedExpression, expression_start,
                      "unterminated expression");
  }
  if (!open_directive_bodies.empty()) {
    return make_error(TranspileErrorKind::UnterminatedTag,
                      open_directive_bodies.back().directive_start, "unterminated directive");
  }
  return make_error(TranspileErrorKind::UnterminatedTag, block_start, "unterminated @markup block");
}

}  // namespace

std::expected<std::string, TranspileError> Transpiler::transpile(std::string_view source) const {
  std::string output;
  output.reserve(source.size());
  std::size_t index = 0;
  while (index < source.size()) {
    if (auto skipped = skip_literal_or_comment(source, index)) {
      output.append(source.substr(index, *skipped - index));
      index = *skipped;
      continue;
    }
    // '@' is no C++ token, so the marker cannot be mistaken for code.
    if (source.substr(index, BLOCK_MARKER.size()) == BLOCK_MARKER &&
        index + BLOCK_MARKER.size() < source.size() && source[index + BLOCK_MARKER.size()] == '{') {
      const std::size_t block_start = index;
      const std::size_t brace_start = index + BLOCK_MARKER.size();
      const auto end_result = find_block_end(source, brace_start, block_start);
      if (!end_result.has_value()) {
        return std::unexpected<TranspileError>{end_result.error()};
      }
      const std::size_t end = *end_result;
      const std::string_view inner = source.substr(brace_start + 1, end - brace_start - 2);
      const MarkupParser parser{inner, brace_start + 1};
      auto parsed = parser.parse();
      if (!parsed.has_value()) {
        return parsed;
      }
      output += *parsed;
      index = end;
      continue;
    }
    const std::size_t run_start = index;
    while (index < source.size() && source[index] != '"' && source[index] != '\'' &&
           source[index] != '/' && source[index] != BLOCK_MARKER.front()) {
      ++index;
    }
    if (index == run_start) {
      ++index;  // a lone '@' that does not start a markup block
    }
    output.append(source.substr(run_start, index - run_start));
  }
  return output;
}

}  // namespace graft::transpile

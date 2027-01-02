#include "markup_parser.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <vector>

#include "digit_separator.hpp"
#include "graft/error.hpp"
#include "graft/html_rules.hpp"

namespace graft::transpile {
namespace {


bool is_whitespace(char character) {
  return character == ' ' || character == '\t' || character == '\n' || character == '\r';
}

bool is_name_start(char character) {
  return (character >= 'A' && character <= 'Z') || (character >= 'a' && character <= 'z');
}

bool is_name_character(char character) {
  return is_name_start(character) || (character >= '0' && character <= '9') || character == '_' ||
         character == '-';
}

bool is_directive_character(char character) {
  return is_name_start(character) || (character >= '0' && character <= '9') || character == '_';
}

std::optional<DirectiveMatch> match_directive(std::string_view markup, std::size_t position) {
  if (position >= markup.size() || markup[position] != '@') {
    return std::nullopt;
  }
  std::size_t index = position + 1;
  const std::size_t name_start = index;
  while (index < markup.size() && is_directive_character(markup[index])) {
    ++index;
  }
  const std::string_view name = markup.substr(name_start, index - name_start);
  if (name.empty() || !is_known_directive_name(name)) {
    return std::nullopt;
  }
  return DirectiveMatch{.name = name, .end = index};
}

std::string_view trim(std::string_view text) {
  std::size_t first = 0;
  while (first < text.size() && is_whitespace(text[first])) {
    ++first;
  }
  std::size_t last = text.size();
  while (last > first && is_whitespace(text[last - 1])) {
    --last;
  }
  return text.substr(first, last - first);
}

// Strips // and /* */ comments outside quoted literals, replacing each
// comment with a space so adjacent tokens stay separate, then trims
// outer whitespace.
std::string normalize_expression_text(std::string_view text) {
  std::string normalized;
  normalized.reserve(text.size());
  std::size_t index = 0;
  while (index < text.size()) {
    const char current = text[index];
    if (current == '"' || (current == '\'' && !is_digit_separator(text, index))) {
      const char quote = current;
      std::size_t literal_end = index + 1;
      while (literal_end < text.size()) {
        if (text[literal_end] == '\\' && literal_end + 1 < text.size()) {
          literal_end += 2;
          continue;
        }
        if (text[literal_end] == quote) {
          ++literal_end;
          break;
        }
        ++literal_end;
      }
      normalized.append(text.substr(index, literal_end - index));
      index = literal_end;
      continue;
    }
    if (current == '/' && index + 1 < text.size() && text[index + 1] == '/') {
      while (index < text.size() && text[index] != '\n') {
        ++index;
      }
      normalized += ' ';
      continue;
    }
    if (current == '/' && index + 1 < text.size() && text[index + 1] == '*') {
      const std::size_t closing = text.find("*/", index + 2);
      index = closing == std::string_view::npos ? text.size() : closing + 2;
      normalized += ' ';
      continue;
    }
    normalized += current;
    ++index;
  }
  return std::string{trim(normalized)};
}

struct HeaderSegment {
  std::string_view text;
  std::size_t offset{0};
};

HeaderSegment trim_header_segment(std::string_view header, std::size_t start, std::size_t end) {
  std::size_t first = start;
  while (first < end && is_whitespace(header[first])) {
    ++first;
  }
  std::size_t last = end;
  while (last > first && is_whitespace(header[last - 1])) {
    --last;
  }
  return HeaderSegment{header.substr(first, last - first), first};
}

bool is_argument_name(std::string_view name) {
  if (name.empty() || !is_name_start(name.front())) {
    return false;
  }
  return std::all_of(name.begin(), name.end(),
                     [](char character) { return is_directive_character(character); });
}

std::size_t skip_whitespace_from(std::string_view text, std::size_t position) {
  while (position < text.size() && is_whitespace(text[position])) {
    ++position;
  }
  return position;
}

// Skips whitespace and // or /* */ comments from position.
std::size_t skip_whitespace_and_comments(std::string_view text, std::size_t position) {
  while (position < text.size()) {
    if (is_whitespace(text[position])) {
      ++position;
    } else if (text[position] == '/' && position + 1 < text.size() && text[position + 1] == '/') {
      while (position < text.size() && text[position] != '\n') {
        ++position;
      }
    } else if (text[position] == '/' && position + 1 < text.size() && text[position + 1] == '*') {
      const std::size_t closing = text.find("*/", position + 2);
      if (closing == std::string_view::npos) {
        return text.size();
      }
      position = closing + 2;
    } else {
      break;
    }
  }
  return position;
}

// True when the `<` at open_index has a matching `>` before the end of
// header, tracking nested template angles and skipping literals, comments
// and nested grouping.
bool has_matching_angle_close(std::string_view header, std::size_t open_index) {
  int angle_depth = 1;
  int paren_depth = 0;
  int bracket_depth = 0;
  int brace_depth = 0;
  std::size_t index = open_index + 1;
  while (index < header.size()) {
    const char current = header[index];
    if (current == '"' || (current == '\'' && !is_digit_separator(header, index))) {
      const char quote = current;
      ++index;
      while (index < header.size() && header[index] != quote) {
        if (header[index] == '\\' && index + 1 < header.size()) {
          index += 2;
        } else {
          ++index;
        }
      }
      if (index < header.size()) {
        ++index;
      }
      continue;
    }
    if (current == '/' && index + 1 < header.size() && header[index + 1] == '/') {
      while (index < header.size() && header[index] != '\n') {
        ++index;
      }
      continue;
    }
    if (current == '/' && index + 1 < header.size() && header[index + 1] == '*') {
      const std::size_t closing = header.find("*/", index + 2);
      if (closing == std::string_view::npos) {
        return false;
      }
      index = closing + 2;
      continue;
    }
    if (current == '(') {
      ++paren_depth;
    } else if (current == ')') {
      if (paren_depth > 0) {
        --paren_depth;
      }
    } else if (current == '[') {
      ++bracket_depth;
    } else if (current == ']') {
      if (bracket_depth > 0) {
        --bracket_depth;
      }
    } else if (current == '{') {
      ++brace_depth;
    } else if (current == '}') {
      if (brace_depth > 0) {
        --brace_depth;
      }
    } else if (paren_depth == 0 && bracket_depth == 0 && brace_depth == 0) {
      if (current == '<') {
        ++angle_depth;
      } else if (current == '>') {
        --angle_depth;
        if (angle_depth == 0) {
          return true;
        }
      }
    }
    ++index;
  }
  return false;
}

// True when the `<` at position follows a name and starts a template
// argument list rather than a comparison.
bool is_template_argument_list_start(std::string_view header, std::size_t position) {
  if (position == 0 || header[position] != '<') {
    return false;
  }
  const char previous = header[position - 1];
  if (!is_name_character(previous) && previous != '>' && previous != ':') {
    return false;
  }
  if (position + 1 < header.size() && header[position + 1] == '=') {
    return false;
  }
  return has_matching_angle_close(header, position);
}

// Splits the header of a named-argument directive at every top-level
// comma; each segment must be a `name =` argument (or empty, for a
// trailing or repeated comma, which is rejected). Nested (), [], {},
// template <>, quoted literals and comments are opaque, so commas such
// as std::pair<int, int>{} stay inside the value.
std::vector<HeaderSegment> split_header_arguments(std::string_view header) {
  std::vector<HeaderSegment> segments;
  if (header.empty()) {
    return segments;
  }
  int paren_depth = 0;
  int bracket_depth = 0;
  int brace_depth = 0;
  int angle_depth = 0;
  std::size_t segment_start = 0;
  std::size_t index = 0;
  while (index < header.size()) {
    const char current = header[index];
    if (current == '"' || (current == '\'' && !is_digit_separator(header, index))) {
      const char quote = current;
      ++index;
      while (index < header.size() && header[index] != quote) {
        if (header[index] == '\\' && index + 1 < header.size()) {
          index += 2;
        } else {
          ++index;
        }
      }
      if (index < header.size()) {
        ++index;
      }
      continue;
    }
    if (current == '/' && index + 1 < header.size() && header[index + 1] == '/') {
      while (index < header.size() && header[index] != '\n') {
        ++index;
      }
      continue;
    }
    if (current == '/' && index + 1 < header.size() && header[index + 1] == '*') {
      const std::size_t closing = header.find("*/", index + 2);
      index = closing == std::string_view::npos ? header.size() : closing + 2;
      continue;
    }
    if (current == '(') {
      ++paren_depth;
    } else if (current == ')') {
      --paren_depth;
    } else if (current == '[') {
      ++bracket_depth;
    } else if (current == ']') {
      --bracket_depth;
    } else if (current == '{') {
      ++brace_depth;
    } else if (current == '}') {
      --brace_depth;
    } else if (current == '<' && paren_depth == 0 && bracket_depth == 0 && brace_depth == 0 &&
               is_template_argument_list_start(header, index)) {
      ++angle_depth;
    } else if (current == '>' && paren_depth == 0 && bracket_depth == 0 && brace_depth == 0 &&
               angle_depth > 0) {
      --angle_depth;
    } else if (current == ',' && paren_depth == 0 && bracket_depth == 0 && brace_depth == 0 &&
               angle_depth == 0) {
      segments.push_back(trim_header_segment(header, segment_start, index));
      segment_start = skip_whitespace_and_comments(header, index + 1);
      index = segment_start;
      continue;
    }
    ++index;
  }
  segments.push_back(trim_header_segment(header, segment_start, header.size()));
  return segments;
}

// True when text holds anything besides whitespace and comments.
bool has_code_content(std::string_view text) {
  std::size_t index = 0;
  while (index < text.size()) {
    if (is_whitespace(text[index])) {
      ++index;
    } else if (text[index] == '/' && index + 1 < text.size() && text[index + 1] == '/') {
      while (index < text.size() && text[index] != '\n') {
        ++index;
      }
    } else if (text[index] == '/' && index + 1 < text.size() && text[index + 1] == '*') {
      const std::size_t closing = text.find("*/", index + 2);
      if (closing == std::string_view::npos) {
        return false;
      }
      index = closing + 2;
    } else {
      return true;
    }
  }
  return false;
}

bool is_boolean_name(std::string_view name) {
  static constexpr std::array<std::string_view, 8> boolean_names{
      "checked", "disabled", "hidden", "multiple", "open", "readonly", "required", "selected"};
  return std::find(boolean_names.begin(), boolean_names.end(), name) != boolean_names.end();
}

std::string quoted(std::string_view content) { return "\"" + std::string{content} + "\""; }

// Attribute string literals are copied verbatim, escape sequences
// included. Raw control characters cannot appear literally inside a
// C++ string literal, so only those are escaped.
std::string escape_raw_control_characters(std::string_view content) {
  std::string escaped;
  escaped.reserve(content.size());
  for (const char character : content) {
    switch (character) {
      case '\n':
        escaped += "\\n";
        break;
      case '\t':
        escaped += "\\t";
        break;
      case '\r':
        escaped += "\\r";
        break;
      default:
        escaped += character;
        break;
    }
  }
  return escaped;
}

std::string join_strings(const std::vector<std::string>& parts, std::string_view separator) {
  std::size_t total_size = separator.size() * (parts.empty() ? 0 : parts.size() - 1);
  for (const std::string& part : parts) {
    total_size += part.size();
  }
  std::string joined;
  joined.reserve(total_size);
  for (std::size_t index = 0; index < parts.size(); ++index) {
    if (index != 0) {
      joined += separator;
    }
    joined += parts[index];
  }
  return joined;
}

}  // namespace

bool is_known_directive_name(std::string_view name) {
  static constexpr std::array<std::string_view, 6> directive_names{
      "if", "for", "fragment", "portal", "suspense", "else"};
  return std::find(directive_names.begin(), directive_names.end(), name) != directive_names.end();
}

MarkupParser::MarkupParser(std::string_view markup, std::size_t source_offset)
    : markup_(markup), source_offset_(source_offset) {}

std::expected<std::string, TranspileError> MarkupParser::parse() const {
  cursor_ = 0;
  skip_whitespace();
  if (cursor_ >= markup_.size()) {
    return make_error(TranspileErrorKind::UnexpectedToken, cursor_, "expected a markup node");
  }
  auto result = parse_node("", 0);
  if (!result.has_value()) {
    return std::unexpected<TranspileError>{result.error()};
  }
  if (result->empty()) {
    return make_error(TranspileErrorKind::UnexpectedToken, cursor_, "expected a markup node");
  }
  skip_whitespace();
  if (cursor_ < markup_.size()) {
    return make_error(TranspileErrorKind::UnexpectedToken, cursor_,
                      "expected a single top-level markup node");
  }
  return result;
}

std::expected<std::string, TranspileError> MarkupParser::parse_node(
    std::string_view foreign_namespace, std::size_t depth,
    bool stop_text_at_closing_brace) const {
  if (depth > 128) {
    return make_error(TranspileErrorKind::UnexpectedToken, cursor_, "markup is nested too deeply");
  }
  skip_whitespace();
  if (cursor_ >= markup_.size()) {
    return make_error(TranspileErrorKind::UnexpectedToken, cursor_, "expected a markup node");
  }
  if (markup_[cursor_] == '<') {
    if (cursor_ + 1 < markup_.size() && markup_[cursor_ + 1] == '/') {
      return make_error(TranspileErrorKind::UnexpectedToken, cursor_, "unexpected closing tag");
    }
    return parse_element(foreign_namespace, depth);
  }
  if (markup_[cursor_] == '{') {
    return parse_expression();
  }
  if (markup_[cursor_] == '@') {
    if (const auto directive = match_directive(markup_, cursor_)) {
      return parse_directive(foreign_namespace, depth, *directive);
    }
    if (cursor_ + 1 < markup_.size() && is_directive_character(markup_[cursor_ + 1])) {
      std::size_t name_end = cursor_ + 1;
      while (name_end < markup_.size() && is_directive_character(markup_[name_end])) {
        ++name_end;
      }
      return make_error(TranspileErrorKind::UnsupportedTag, cursor_,
                        "unsupported directive: @" +
                            std::string{markup_.substr(cursor_ + 1, name_end - cursor_ - 1)});
    }
  }
  const std::size_t start = cursor_;
  while (cursor_ < markup_.size() && markup_[cursor_] != '<' && markup_[cursor_] != '{' &&
         !(stop_text_at_closing_brace && markup_[cursor_] == '}')) {
    if (markup_[cursor_] == '@') {
      if (const auto directive = match_directive(markup_, cursor_)) {
        const std::size_t next = skip_whitespace_from(markup_, directive->end);
        if (next < markup_.size() && (markup_[next] == '(' || markup_[next] == '{')) {
          return make_error(TranspileErrorKind::UnexpectedToken, cursor_,
                            "directive @" + std::string{directive->name} + " must not follow text");
        }
      }
    }
    ++cursor_;
  }
  const std::string_view text = trim(markup_.substr(start, cursor_ - start));
  if (text.empty()) {
    return std::string{};
  }
  return "graft::text_node(" + quoted(escape_text(text)) + ")";
}

std::expected<std::string, TranspileError> MarkupParser::parse_directive(
    std::string_view foreign_namespace, std::size_t depth, DirectiveMatch directive) const {
  const std::size_t directive_start = cursor_;
  cursor_ = directive.end;
  if (directive.name == "else") {
    return make_error(TranspileErrorKind::UnexpectedToken, directive_start, "unexpected @else");
  }
  if (directive.name == "fragment") {
    auto children = parse_directive_body(foreign_namespace, depth, directive_start);
    if (!children.has_value()) {
      return std::unexpected<TranspileError>{children.error()};
    }
    return "graft::fragment(std::vector<graft::Node>{" + join_strings(*children, ", ") + "})";
  }
  if (directive.name == "if") {
    auto condition = parse_parenthesized_header("if");
    if (!condition.has_value()) {
      return std::unexpected<TranspileError>{condition.error()};
    }
    const std::string condition_text = normalize_expression_text(*condition);
    if (condition_text.empty()) {
      return make_error(TranspileErrorKind::UnexpectedToken, directive_start,
                        "expected a condition after @if");
    }
    auto then_children = parse_directive_body(foreign_namespace, depth, directive_start);
    if (!then_children.has_value()) {
      return std::unexpected<TranspileError>{then_children.error()};
    }
    std::vector<std::string> else_children;
    skip_whitespace();
    // Only whitespace may separate an @if body from its @else; a comment
    // starts a text run and must not strand the @else as raw output.
    const std::size_t after_comments = skip_whitespace_and_comments(markup_, cursor_);
    if (after_comments > cursor_ && after_comments < markup_.size() &&
        markup_[after_comments] == '@') {
      if (const auto separated_else = match_directive(markup_, after_comments);
          separated_else.has_value() && separated_else->name == "else") {
        return make_error(TranspileErrorKind::UnexpectedToken, after_comments,
                          "unexpected @else");
      }
    }
    if (cursor_ < markup_.size() && markup_[cursor_] == '@') {
      if (const auto else_match = match_directive(markup_, cursor_);
          else_match.has_value() && else_match->name == "else") {
        const std::size_t else_start = cursor_;
        cursor_ = else_match->end;
        auto parsed_else = parse_directive_body(foreign_namespace, depth, else_start);
        if (!parsed_else.has_value()) {
          return std::unexpected<TranspileError>{parsed_else.error()};
        }
        else_children = std::move(*parsed_else);
        skip_whitespace();
        // Only whitespace may separate an @else body from a second @else;
        // a comment starts a text run and must not strand it as raw output.
        const std::size_t after_comments = skip_whitespace_and_comments(markup_, cursor_);
        if (after_comments > cursor_ && after_comments < markup_.size() &&
            markup_[after_comments] == '@') {
          if (const auto separated_else = match_directive(markup_, after_comments);
              separated_else.has_value() && separated_else->name == "else") {
            return make_error(TranspileErrorKind::UnexpectedToken, after_comments,
                              "unexpected @else");
          }
        }
        if (cursor_ < markup_.size() && markup_[cursor_] == '@') {
          if (const auto second_else = match_directive(markup_, cursor_);
              second_else.has_value() && second_else->name == "else") {
            return make_error(TranspileErrorKind::UnexpectedToken, cursor_, "unexpected @else");
          }
        }
      }
    }
    return "(" + condition_text + " ? " + directive_body_node(*then_children) + " : " +
           directive_body_node(else_children) + ")";
  }
  if (directive.name == "for") {
    auto header = parse_parenthesized_header("for");
    if (!header.has_value()) {
      return std::unexpected<TranspileError>{header.error()};
    }
    const std::string header_text = normalize_expression_text(*header);
    if (header_text.empty()) {
      return make_error(TranspileErrorKind::UnexpectedToken, directive_start,
                        "expected a header after @for");
    }
    auto children = parse_directive_body(foreign_namespace, depth, directive_start);
    if (!children.has_value()) {
      return std::unexpected<TranspileError>{children.error()};
    }
    const std::string loop_nodes = "graft_loop_nodes_" + std::to_string(directive_start);
    std::string result = "graft::fragment([&]() { std::vector<graft::Node> " + loop_nodes +
                         "; for (" + header_text + ") { ";
    for (const std::string& child : *children) {
      result += loop_nodes + ".push_back(" + child + "); ";
    }
    result += "} return " + loop_nodes + "; }())";
    return result;
  }
  if (directive.name == "suspense") {
    auto fallback = parse_named_directive_argument("suspense", "fallback");
    if (!fallback.has_value()) {
      return std::unexpected<TranspileError>{fallback.error()};
    }
    auto children = parse_directive_body(foreign_namespace, depth, directive_start);
    if (!children.has_value()) {
      return std::unexpected<TranspileError>{children.error()};
    }
    return "graft::suspense(" + *fallback + ", std::vector<graft::Node>{" +
           join_strings(*children, ", ") + "})";
  }
  if (directive.name == "portal") {
    auto target = parse_named_directive_argument("portal", "target");
    if (!target.has_value()) {
      return std::unexpected<TranspileError>{target.error()};
    }
    auto children = parse_directive_body(foreign_namespace, depth, directive_start);
    if (!children.has_value()) {
      return std::unexpected<TranspileError>{children.error()};
    }
    return "graft::portal(" + directive_body_node(*children) + ", " + *target + ")";
  }
  return make_error(TranspileErrorKind::UnsupportedTag, directive_start,
                    "unsupported directive: @" + std::string{directive.name});
}

std::expected<std::string, TranspileError> MarkupParser::parse_parenthesized_header(
    std::string_view directive_name) const {
  skip_whitespace();
  if (cursor_ >= markup_.size() || markup_[cursor_] != '(') {
    return make_error(TranspileErrorKind::UnexpectedToken, cursor_,
                      "expected a parenthesized header after @" + std::string{directive_name});
  }
  const std::size_t header_start = cursor_;
  ++cursor_;
  int depth = 1;
  while (cursor_ < markup_.size()) {
    const char current = markup_[cursor_];
    if (current == '/' && cursor_ + 1 < markup_.size() && markup_[cursor_ + 1] == '/') {
      while (cursor_ < markup_.size() && markup_[cursor_] != '\n') {
        ++cursor_;
      }
    } else if (current == '/' && cursor_ + 1 < markup_.size() && markup_[cursor_ + 1] == '*') {
      const std::size_t closing = markup_.find("*/", cursor_ + 2);
      if (closing == std::string_view::npos) {
        return make_error(TranspileErrorKind::UnterminatedExpression, header_start,
                          "unterminated directive header");
      }
      cursor_ = closing + 2;
    } else if (current == '"' || (current == '\'' && !is_digit_separator(markup_, cursor_))) {
      const char quote = current;
      const std::size_t string_start = cursor_;
      ++cursor_;
      while (cursor_ < markup_.size() && markup_[cursor_] != quote) {
        if (markup_[cursor_] == '\\' && cursor_ + 1 < markup_.size()) {
          cursor_ += 2;
        } else {
          ++cursor_;
        }
      }
      if (cursor_ >= markup_.size()) {
        return make_error(quote == '"' ? TranspileErrorKind::UnterminatedString
                                       : TranspileErrorKind::UnterminatedExpression,
                          quote == '"' ? string_start : header_start,
                          quote == '"' ? "unterminated string literal"
                                       : "unterminated directive header");
      }
      ++cursor_;
    } else if (current == '(') {
      ++depth;
      ++cursor_;
    } else if (current == ')') {
      --depth;
      ++cursor_;
      if (depth == 0) {
        return std::string{
            trim(markup_.substr(header_start + 1, cursor_ - header_start - 2))};
      }
    } else {
      ++cursor_;
    }
  }
  return make_error(TranspileErrorKind::UnterminatedExpression, header_start,
                    "unterminated directive header");
}

std::expected<std::string, TranspileError> MarkupParser::parse_named_directive_argument(
    std::string_view directive_name, std::string_view argument_name) const {
  skip_whitespace();
  const std::size_t open_paren = cursor_;
  auto header = parse_parenthesized_header(directive_name);
  if (!header.has_value()) {
    return std::unexpected<TranspileError>{header.error()};
  }
  const std::size_t content_start = skip_whitespace_from(markup_, open_paren + 1);
  const std::string directive_label = "@" + std::string{directive_name};
  std::string argument_value;
  bool argument_seen = false;
  for (const HeaderSegment& segment : split_header_arguments(*header)) {
    const std::string normalized_segment = normalize_expression_text(segment.text);
    const std::string_view text = normalized_segment;
    const std::size_t segment_position = content_start + segment.offset;
    const std::size_t equals = text.find('=');
    if (equals == std::string_view::npos) {
      return make_error(TranspileErrorKind::UnexpectedToken, segment_position,
                        "expected a named argument after " + directive_label);
    }
    const std::string_view name = trim(text.substr(0, equals));
    const std::string_view value = trim(text.substr(equals + 1));
    if (name.empty() || value.empty() || !is_argument_name(name) || value.front() == '=') {
      return make_error(TranspileErrorKind::UnexpectedToken, segment_position,
                        "expected a named argument after " + directive_label);
    }
    if (name != argument_name) {
      return make_error(TranspileErrorKind::UnsupportedAttribute, segment_position,
                        "unsupported " + directive_label + " argument: " + std::string{name});
    }
    if (argument_seen) {
      return make_error(TranspileErrorKind::DuplicateAttribute, segment_position,
                        "duplicate " + directive_label + " argument: " + std::string{name});
    }
    argument_seen = true;
    argument_value = std::string{value};
  }
  if (!argument_seen) {
    return make_error(TranspileErrorKind::UnexpectedToken, open_paren,
                      "expected " + std::string{argument_name} + " argument after " +
                          directive_label);
  }
  return argument_value;
}

std::expected<std::vector<std::string>, TranspileError> MarkupParser::parse_directive_body(
    std::string_view foreign_namespace, std::size_t depth, std::size_t directive_start) const {
  skip_whitespace();
  if (cursor_ >= markup_.size() || markup_[cursor_] != '{') {
    return make_error(TranspileErrorKind::UnexpectedToken, cursor_, "expected a directive body");
  }
  ++cursor_;
  std::vector<std::string> children;
  while (true) {
    skip_whitespace();
    if (cursor_ >= markup_.size()) {
      return make_error(TranspileErrorKind::UnterminatedTag, directive_start,
                        "unterminated directive");
    }
    if (markup_[cursor_] == '}') {
      ++cursor_;
      return children;
    }
    auto child = parse_node(foreign_namespace, depth + 1, true);
    if (!child.has_value()) {
      return std::unexpected<TranspileError>{child.error()};
    }
    if (!child->empty()) {
      children.push_back(std::move(*child));
    }
  }
}

std::string MarkupParser::directive_body_node(const std::vector<std::string>& children) {
  if (children.size() == 1) {
    return children.front();
  }
  return "graft::fragment(std::vector<graft::Node>{" + join_strings(children, ", ") + "})";
}

std::expected<std::string, TranspileError> MarkupParser::parse_element(std::string_view foreign_namespace,
                                                                        std::size_t depth) const {
  if (depth >= 128) {
    return make_error(TranspileErrorKind::UnexpectedToken, cursor_, "markup is nested too deeply");
  }
  const std::size_t element_start = cursor_;
  ++cursor_;  // consume '<'
  if (cursor_ >= markup_.size()) {
    return make_error(TranspileErrorKind::UnterminatedTag, element_start, "unterminated tag");
  }
  if (!is_name_start(markup_[cursor_])) {
    return make_error(TranspileErrorKind::UnexpectedToken, cursor_, "expected a tag name");
  }
  const std::string_view tag_name = scan_name();
  if (tag_name == "Provide") {
    return parse_provide(foreign_namespace, depth, element_start);
  }
  skip_whitespace();
  if (cursor_ < markup_.size() && markup_[cursor_] == '<') {
    return make_error(TranspileErrorKind::UnsupportedTag, element_start,
                      "generic tags other than Provide are not supported");
  }
  if (tag_name.front() >= 'A' && tag_name.front() <= 'Z') {
    return parse_component(tag_name, foreign_namespace, depth, element_start);
  }
  return parse_dom_element(tag_name, foreign_namespace, depth, element_start);
}

std::expected<std::string, TranspileError> MarkupParser::parse_dom_element(
    std::string_view tag_name, std::string_view foreign_namespace, std::size_t depth,
    std::size_t element_start) const {
  auto attribute_list = parse_attribute_list(element_start);
  if (!attribute_list.has_value()) {
    return std::unexpected<TranspileError>{attribute_list.error()};
  }

  // A static xmlns attribute declares the element's namespace.
  std::optional<std::string> declared_namespace;
  for (const ParsedAttribute& parsed : attribute_list->attributes) {
    if (parsed.name == "xmlns" && parsed.has_value && !parsed.value.is_expression &&
        !parsed.value.string_value.empty()) {
      declared_namespace = parsed.value.string_value;
    }
  }
  const std::optional<std::string> resolved_namespace = resolve_namespace(
      tag_name, declared_namespace,
      foreign_namespace.empty() ? std::nullopt
                                : std::optional<std::string>{foreign_namespace});
  const std::string element_namespace = resolved_namespace.value_or(std::string{});
  const std::string children_namespace =
      namespace_for_children(tag_name, resolved_namespace).value_or(std::string{});

  std::vector<std::string> attribute_emissions;
  std::vector<std::string_view> seen_names;
  for (const ParsedAttribute& parsed : attribute_list->attributes) {
    if (std::find(seen_names.begin(), seen_names.end(), parsed.name) != seen_names.end()) {
      return make_error(TranspileErrorKind::DuplicateAttribute, parsed.attribute_start,
                        "duplicate attribute");
    }
    seen_names.push_back(parsed.name);
    auto emission = emit_dom_attribute(parsed);
    if (!emission.has_value()) {
      return std::unexpected<TranspileError>{emission.error()};
    }
    attribute_emissions.push_back(std::move(*emission));
  }

  auto child_emissions =
      parse_children_if_open(tag_name, children_namespace, depth, element_start,
                             attribute_list->self_closing);
  if (!child_emissions.has_value()) {
    return std::unexpected<TranspileError>{child_emissions.error()};
  }

  std::string result = "graft::element(" + quoted(tag_name);
  if (!element_namespace.empty()) {
    result += ", \"" + escape_raw_control_characters(element_namespace) + "\"";
  }
  result += ")";
  for (const std::string& emission : attribute_emissions) {
    result += emission;
  }
  for (const std::string& emission : *child_emissions) {
    result += ".child(" + emission + ")";
  }
  result += ".build()";
  return result;
}

std::expected<std::string, TranspileError> MarkupParser::parse_component(
    std::string_view tag_name, std::string_view foreign_namespace, std::size_t depth,
    std::size_t element_start) const {
  auto attribute_list = parse_attribute_list(element_start);
  if (!attribute_list.has_value()) {
    return std::unexpected<TranspileError>{attribute_list.error()};
  }

  std::vector<std::string> fields;
  std::vector<std::string_view> seen_names;
  std::optional<std::string> key_expression;
  std::size_t children_attribute_start{0};
  bool has_children_attribute = false;
  std::string children_field;
  for (const ParsedAttribute& parsed : attribute_list->attributes) {
    if (parsed.name == "children") {
      has_children_attribute = true;
      children_attribute_start = parsed.attribute_start;
      if (auto check = require_expression_attribute(
              parsed, TranspileErrorKind::UnsupportedAttribute,
              "children requires an expression value");
          !check.has_value()) {
        return std::unexpected<TranspileError>{check.error()};
      }
    }
    if (parsed.name.starts_with("on:")) {
      return make_error(TranspileErrorKind::UnsupportedAttribute, parsed.attribute_start,
                        "events are not supported on component tags");
    }
    if (parsed.name == "element_ref") {
      return make_error(TranspileErrorKind::UnsupportedAttribute, parsed.attribute_start,
                        "element_ref is only supported on elements");
    }
    if (std::find(seen_names.begin(), seen_names.end(), parsed.name) != seen_names.end()) {
      return make_error(TranspileErrorKind::DuplicateAttribute, parsed.attribute_start,
                        "duplicate attribute");
    }
    seen_names.push_back(parsed.name);
    if (parsed.name == "key") {
      if (auto check = require_expression_attribute(
              parsed, TranspileErrorKind::UnexpectedToken, "expected an expression value");
          !check.has_value()) {
        return std::unexpected<TranspileError>{check.error()};
      }
      key_expression = parsed.value.expression;
      continue;
    }
    std::string field;
    if (!parsed.has_value) {
      field = std::string{"."} + std::string{parsed.name} + " = true";
    } else if (parsed.value.is_expression) {
      field = std::string{"."} + std::string{parsed.name} + " = " + parsed.value.expression;
    } else {
      field = std::string{"."} + std::string{parsed.name} + " = std::string{\"" +
              escape_raw_control_characters(parsed.value.string_value) + "\"}";
    }
    if (parsed.name == "children") {
      children_field = std::move(field);
    } else {
      fields.push_back(std::move(field));
    }
  }
  if (has_children_attribute) {
    fields.push_back(std::move(children_field));
  }

  auto child_emissions = parse_children_if_open(tag_name, foreign_namespace, depth, element_start,
                                                attribute_list->self_closing);
  if (!child_emissions.has_value()) {
    return std::unexpected<TranspileError>{child_emissions.error()};
  }
  if (has_children_attribute && !child_emissions->empty()) {
    return make_error(TranspileErrorKind::DuplicateAttribute, children_attribute_start,
                      "children attribute conflicts with markup children");
  }

  std::string result = "graft::component<" + std::string{tag_name} + "Props>(&" +
                       std::string{tag_name} + ", " + std::string{tag_name} + "Props{";
  if (!fields.empty()) {
    result += join_strings(fields, ", ");
  }
  if (!child_emissions->empty()) {
    if (!fields.empty()) {
      result += ", ";
    }
    result += ".children = std::vector<graft::Node>{" +
              join_strings(*child_emissions, ", ") + "}";
  }
  result += "}";
  if (key_expression) {
    result += ", ";
    result += *key_expression;
  }
  result += ")";
  return result;
}

std::expected<std::string, TranspileError> MarkupParser::parse_provide(
    std::string_view foreign_namespace, std::size_t depth, std::size_t element_start) const {
  skip_whitespace();
  if (cursor_ >= markup_.size() || markup_[cursor_] != '<') {
    return make_error(TranspileErrorKind::UnexpectedToken, cursor_,
                      "expected a <Type> argument after Provide");
  }
  ++cursor_;  // consume '<'
  const std::size_t type_start = cursor_;
  int type_depth = 1;
  while (cursor_ < markup_.size() && type_depth != 0) {
    if (markup_[cursor_] == '<') {
      ++type_depth;
    } else if (markup_[cursor_] == '>') {
      --type_depth;
    }
    ++cursor_;
  }
  if (type_depth != 0) {
    return make_error(TranspileErrorKind::UnterminatedTag, element_start, "unterminated tag");
  }
  const std::string_view value_type = trim(markup_.substr(type_start, cursor_ - type_start - 1));
  if (value_type.empty()) {
    return make_error(TranspileErrorKind::UnexpectedToken, type_start, "expected a type");
  }

  auto attribute_list = parse_attribute_list(element_start);
  if (!attribute_list.has_value()) {
    return std::unexpected<TranspileError>{attribute_list.error()};
  }

  std::string value_expression;
  bool has_value_attribute = false;
  for (const ParsedAttribute& parsed : attribute_list->attributes) {
    if (parsed.name == "element_ref") {
      return make_error(TranspileErrorKind::UnsupportedAttribute, parsed.attribute_start,
                        "element_ref is only supported on elements");
    }
    if (has_value_attribute && parsed.name == "value") {
      return make_error(TranspileErrorKind::DuplicateAttribute, parsed.attribute_start,
                        "duplicate value attribute");
    }
    if (parsed.name != "value") {
      return make_error(TranspileErrorKind::UnsupportedAttribute, parsed.attribute_start,
                        "Provide accepts only a value attribute");
    }
    if (auto check = require_expression_attribute(
            parsed, TranspileErrorKind::UnexpectedToken, "value requires an expression");
        !check.has_value()) {
      return std::unexpected<TranspileError>{check.error()};
    }
    value_expression = parsed.value.expression;
    has_value_attribute = true;
  }
  if (!has_value_attribute) {
    return make_error(TranspileErrorKind::UnsupportedAttribute, element_start,
                      "Provide requires a value attribute");
  }

  auto child_emissions = parse_children_if_open("Provide", foreign_namespace, depth, element_start,
                                                attribute_list->self_closing);
  if (!child_emissions.has_value()) {
    return std::unexpected<TranspileError>{child_emissions.error()};
  }

  return "graft::provide_value<" + std::string{value_type} + ">(" + value_expression +
         ", std::vector<graft::Node>{" + join_strings(*child_emissions, ", ") + "})";
}

std::expected<std::vector<std::string>, TranspileError> MarkupParser::parse_children_if_open(
    std::string_view tag_name, std::string_view foreign_namespace, std::size_t depth, std::size_t element_start,
    bool self_closing) const {
  if (self_closing) {
    return std::vector<std::string>{};
  }
  std::vector<std::string> child_emissions;
  while (true) {
    skip_whitespace();
    if (cursor_ >= markup_.size()) {
      return make_error(TranspileErrorKind::UnterminatedTag, element_start, "unterminated tag");
    }
    if (cursor_ + 1 < markup_.size() && markup_[cursor_] == '<' && markup_[cursor_ + 1] == '/') {
      const std::size_t closing_start = cursor_;
      cursor_ += 2;
      if (cursor_ >= markup_.size()) {
        return make_error(TranspileErrorKind::UnterminatedTag, element_start, "unterminated tag");
      }
      if (!is_name_start(markup_[cursor_])) {
        return make_error(TranspileErrorKind::UnexpectedToken, cursor_,
                          "expected a closing tag name");
      }
      const std::string_view closing_name = scan_name();
      skip_whitespace();
      if (cursor_ >= markup_.size() || markup_[cursor_] != '>') {
        return make_error(TranspileErrorKind::UnterminatedTag, element_start, "unterminated tag");
      }
      ++cursor_;
      if (closing_name != tag_name) {
        return make_error(TranspileErrorKind::UnexpectedToken, closing_start,
                          "closing tag does not match opening tag");
      }
      return child_emissions;
    }
    auto child = parse_node(foreign_namespace, depth + 1);
    if (!child.has_value()) {
      return std::unexpected<TranspileError>{child.error()};
    }
    if (!child->empty()) {
      child_emissions.push_back(std::move(*child));
    }
  }
}

std::expected<MarkupParser::AttributeList, TranspileError> MarkupParser::parse_attribute_list(
    std::size_t element_start) const {
  AttributeList attribute_list;
  while (true) {
    skip_whitespace();
    if (cursor_ >= markup_.size()) {
      return make_error(TranspileErrorKind::UnterminatedTag, element_start, "unterminated tag");
    }
    if (markup_[cursor_] == '>') {
      ++cursor_;
      return attribute_list;
    }
    if (markup_[cursor_] == '/' && cursor_ + 1 < markup_.size() && markup_[cursor_ + 1] == '>') {
      cursor_ += 2;
      attribute_list.self_closing = true;
      return attribute_list;
    }
    const std::size_t attribute_start = cursor_;
    auto attribute_name = parse_attribute_name();
    if (!attribute_name.has_value()) {
      return std::unexpected<TranspileError>{attribute_name.error()};
    }
    ParsedAttribute parsed{.name = *attribute_name, .attribute_start = attribute_start};
    skip_whitespace();
    if (cursor_ < markup_.size() && markup_[cursor_] == '=') {
      ++cursor_;
      auto value = parse_attribute_value(element_start);
      if (!value.has_value()) {
        return std::unexpected<TranspileError>{value.error()};
      }
      parsed.has_value = true;
      parsed.value = std::move(*value);
    }
    attribute_list.attributes.push_back(std::move(parsed));
  }
}

std::expected<void, TranspileError> MarkupParser::require_expression_attribute(
    const ParsedAttribute& parsed, TranspileErrorKind kind, std::string message) const {
  if (!parsed.has_value || !parsed.value.is_expression) {
    return make_error(kind, parsed.attribute_start, std::move(message));
  }
  return {};
}

std::expected<std::string, TranspileError> MarkupParser::emit_dom_attribute(
    const ParsedAttribute& parsed) const {
  if (parsed.name == "key" || parsed.name == "element_ref" || parsed.name.starts_with("on:")) {
    if (auto check = require_expression_attribute(
            parsed, TranspileErrorKind::UnexpectedToken, "expected an expression value");
        !check.has_value()) {
      return std::unexpected<TranspileError>{check.error()};
    }
  }
  if (!parsed.has_value) {
    return ".boolean_attribute(" + quoted(parsed.name) + ", true)";
  }
  if (!parsed.value.is_expression) {
    return ".attribute(" + quoted(parsed.name) + ", \"" +
           escape_raw_control_characters(parsed.value.string_value) + "\")";
  }
  if (parsed.name == "key") {
    return ".key(" + parsed.value.expression + ")";
  }
  if (parsed.name == "element_ref") {
    return ".element_ref(" + parsed.value.expression + ")";
  }
  if (parsed.name.starts_with("on:")) {
    return ".event(" + quoted(parsed.name.substr(3)) + ", " + parsed.value.expression + ")";
  }
  if (is_boolean_name(parsed.name)) {
    return ".boolean_attribute(" + quoted(parsed.name) + ", " + parsed.value.expression + ")";
  }
  return ".attribute(" + quoted(parsed.name) + ", " + parsed.value.expression + ")";
}

std::string_view MarkupParser::scan_name() const {
  const std::size_t start = cursor_;
  while (cursor_ < markup_.size() && is_name_character(markup_[cursor_])) {
    ++cursor_;
  }
  return markup_.substr(start, cursor_ - start);
}

std::expected<std::string_view, TranspileError> MarkupParser::parse_attribute_name() const {
  if (cursor_ >= markup_.size() || !is_name_start(markup_[cursor_])) {
    return make_error(TranspileErrorKind::UnexpectedToken, cursor_, "expected an attribute");
  }
  const std::size_t name_start = cursor_;
  std::string_view first_segment = scan_name();
  if (cursor_ < markup_.size() && markup_[cursor_] == ':') {
    if (first_segment != "on") {
      return make_error(TranspileErrorKind::UnexpectedToken, cursor_,
                        "':' is only allowed in on:<name> event attributes");
    }
    ++cursor_;  // the ':' in an on:<name> event attribute
    if (cursor_ >= markup_.size() || !is_name_start(markup_[cursor_])) {
      return make_error(TranspileErrorKind::UnexpectedToken, cursor_,
                        "expected an event name after 'on:'");
    }
    scan_name();
  }
  return markup_.substr(name_start, cursor_ - name_start);
}

std::expected<MarkupParser::AttributeValue, TranspileError> MarkupParser::parse_attribute_value(
    std::size_t element_start) const {
  skip_whitespace();
  if (cursor_ >= markup_.size()) {
    return make_error(TranspileErrorKind::UnterminatedTag, element_start, "unterminated tag");
  }
  if (markup_[cursor_] == '"') {
    const std::size_t string_start = cursor_;
    ++cursor_;
    const std::size_t content_start = cursor_;
    while (cursor_ < markup_.size() && markup_[cursor_] != '"') {
      if (markup_[cursor_] == '\\' && cursor_ + 1 < markup_.size()) {
        cursor_ += 2;
      } else {
        ++cursor_;
      }
    }
    if (cursor_ >= markup_.size()) {
      return make_error(TranspileErrorKind::UnterminatedString, string_start,
                        "unterminated string literal");
    }
    AttributeValue value{.is_expression = false,
                         .string_value = std::string{markup_.substr(content_start, cursor_ - content_start)}};
    ++cursor_;  // consume closing quote
    return value;
  }
  if (markup_[cursor_] == '{') {
    auto expression = parse_expression();
    if (!expression.has_value()) {
      return std::unexpected<TranspileError>{expression.error()};
    }
    return AttributeValue{.is_expression = true, .expression = std::move(*expression)};
  }
  return make_error(TranspileErrorKind::UnexpectedToken, cursor_, "expected an attribute value");
}

std::expected<std::string, TranspileError> MarkupParser::parse_expression() const {
  const std::size_t expression_start = cursor_;
  ++cursor_;  // consume '{'
  int depth = 1;
  while (cursor_ < markup_.size()) {
    const char current = markup_[cursor_];
    if (current == '/' && cursor_ + 1 < markup_.size() && markup_[cursor_ + 1] == '/') {
      while (cursor_ < markup_.size() && markup_[cursor_] != '\n') {
        ++cursor_;
      }
    } else if (current == '/' && cursor_ + 1 < markup_.size() && markup_[cursor_ + 1] == '*') {
      const std::size_t closing = markup_.find("*/", cursor_ + 2);
      if (closing == std::string_view::npos) {
        return make_error(TranspileErrorKind::UnterminatedExpression, expression_start,
                          "unterminated expression");
      }
      cursor_ = closing + 2;
    } else if (current == '"' ||
               (current == '\'' && !is_digit_separator(markup_, cursor_))) {
      const char quote = current;
      const std::size_t string_start = cursor_;
      ++cursor_;
      while (cursor_ < markup_.size() && markup_[cursor_] != quote) {
        if (markup_[cursor_] == '\\' && cursor_ + 1 < markup_.size()) {
          cursor_ += 2;
        } else {
          ++cursor_;
        }
      }
      if (cursor_ >= markup_.size()) {
        return make_error(quote == '"' ? TranspileErrorKind::UnterminatedString
                                       : TranspileErrorKind::UnterminatedExpression,
                          quote == '"' ? string_start : expression_start,
                          quote == '"' ? "unterminated string literal" : "unterminated expression");
      }
      ++cursor_;
    } else if (current == '{') {
      ++depth;
      ++cursor_;
    } else if (current == '}') {
      --depth;
      ++cursor_;
      if (depth == 0) {
        const std::string_view inner =
            trim(markup_.substr(expression_start + 1, cursor_ - expression_start - 2));
        if (!has_code_content(inner)) {
          return make_error(TranspileErrorKind::UnexpectedToken, expression_start,
                            "empty expression");
        }
        return std::string{inner};
      }
    } else {
      ++cursor_;
    }
  }
  return make_error(TranspileErrorKind::UnterminatedExpression, expression_start,
                    "unterminated expression");
}

std::string MarkupParser::escape_text(std::string_view text) const {
  std::string escaped;
  escaped.reserve(text.size());
  for (const char character : text) {
    switch (character) {
      case '\\':
        escaped += "\\\\";
        break;
      case '"':
        escaped += "\\\"";
        break;
      case '\n':
        escaped += "\\n";
        break;
      case '\t':
        escaped += "\\t";
        break;
      case '\r':
        escaped += "\\r";
        break;
      default:
        escaped += character;
        break;
    }
  }
  return escaped;
}

std::size_t MarkupParser::absolute_offset(std::size_t position) const {
  return source_offset_ + position;
}

std::unexpected<TranspileError> MarkupParser::make_error(TranspileErrorKind kind,
                                                         std::size_t position,
                                                         std::string message) const {
  message += " at byte offset " + std::to_string(absolute_offset(position));
  return std::unexpected<TranspileError>{TranspileError{kind, std::move(message)}};
}

void MarkupParser::skip_whitespace() const {
  while (cursor_ < markup_.size() && is_whitespace(markup_[cursor_])) {
    ++cursor_;
  }
}

}  // namespace graft::transpile

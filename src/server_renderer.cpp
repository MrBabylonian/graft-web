#include "graft/server_renderer.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "graft/component.hpp"
#include "graft/html_rules.hpp"
#include "graft/hydration_markers.hpp"
#include "graft/failure_reporter.hpp"
#include "graft/scope.hpp"

namespace graft {

namespace {

constexpr std::array<std::string_view, 14> VOID_TAGS = {
    "area", "base", "br",   "col",   "embed", "hr",  "img",
    "input", "link", "meta", "param", "source", "track", "wbr"};

bool is_void_element(std::string_view tag_name,
                     const std::optional<std::string>& element_namespace) {
  return is_html_namespace(element_namespace) &&
         std::ranges::any_of(VOID_TAGS, [tag_name](std::string_view void_tag) {
           return is_tag(tag_name, void_tag);
         });
}

// The parser drops one newline right after these opening tags, so a
// text that starts with one needs a second to survive.
bool drops_leading_newline(std::string_view tag_name,
                           const std::optional<std::string>& element_namespace) {
  return is_html_namespace(element_namespace) &&
         (is_tag(tag_name, "pre") || is_tag(tag_name, "textarea") || is_tag(tag_name, "listing"));
}

// What ends a name in markup.
constexpr std::string_view NAME_DELIMITERS = "\"'<>/=";

// A name the parser reads back as that one name. Anything else could
// add markup of its own, and a browser refuses it on a live element.
bool is_valid_name(std::string_view name) {
  return !name.empty() && std::ranges::none_of(name, [](unsigned char character) {
    return character <= ' ' || character == 0x7F ||
           NAME_DELIMITERS.find(static_cast<char>(character)) != std::string_view::npos;
  });
}

bool is_valid_tag_name(std::string_view name) {
  return is_valid_name(name) && std::isalpha(static_cast<unsigned char>(name.front())) != 0;
}

// Rewrites the second character of every occurrence, ignoring case.
// Built in one pass: the text may hold many.
std::string escape_second_character(const std::string& content, std::string_view sequence,
                                    std::string_view escaped) {
  const auto same_letter = [](unsigned char left, unsigned char right) {
    return std::tolower(left) == std::tolower(right);
  };
  std::string rewritten;
  rewritten.reserve(content.size());
  std::string_view remaining{content};
  while (true) {
    const auto found = std::ranges::search(remaining, sequence, same_letter);
    if (found.empty()) {
      rewritten += remaining;
      return rewritten;
    }
    const auto offset = static_cast<std::size_t>(found.begin() - remaining.begin());
    rewritten += remaining.substr(0, offset + 1);
    rewritten += escaped;
    remaining.remove_prefix(offset + 2);
  }
}

// Inside script and style the parser looks only for the closing tag,
// and in script also for "<!--", which changes how it looks. Both
// escapes leave a JS, CSS or JSON string saying what it said.
std::string defuse_raw_text(std::string content, std::string_view tag_name) {
  content = escape_second_character(content, "</" + std::string{tag_name}, "\\/");
  if (tag_name == "script") {
    content = escape_second_character(content, "<!--", "\\u0021");
  }
  return content;
}

class ServerWriter {
 public:
  std::string finish() { return std::move(output_); }

  void write_node(const Node& node, ComponentScope* enclosing_scope) {
    if (const auto* text_node = std::get_if<TextNode>(&node)) {
      write_text(text_node->text_content);
    } else if (const auto* element_node = std::get_if<ElementNode>(&node)) {
      write_element(*element_node, enclosing_scope);
    } else if (const auto* fragment_node = std::get_if<FragmentNode>(&node)) {
      write_children(fragment_node->children, enclosing_scope);
    } else if (const auto* context_node = std::get_if<ContextNode>(&node)) {
      context_stack_.push_back(make_context_entry(*context_node));
      struct PopContext {
        std::vector<ContextEntry>& stack;
        ~PopContext() { stack.pop_back(); }
      } pop_context{context_stack_};
      write_children(context_node->children, enclosing_scope);
    } else if (const auto* component_node = std::get_if<ComponentNode>(&node)) {
      write_component(*component_node, enclosing_scope);
    } else if (const auto* suspense_node = std::get_if<SuspenseNode>(&node)) {
      write_suspense(*suspense_node, enclosing_scope);
    }
    // A portal's content belongs to another host: nothing to emit here.
  }

 private:
  void write_children(const std::vector<Node>& children, ComponentScope* enclosing_scope) {
    for (const Node& child : children) {
      write_node(child, enclosing_scope);
    }
  }

  void write_component(const ComponentNode& component_node, ComponentScope* enclosing_scope) {
    ComponentScope scope{component_node.construct_component(), {}};
    scope.set_parent(enclosing_scope);
    if (!context_stack_.empty()) {
      scope.set_inherited_context(
          std::vector<ContextEntry>(context_stack_.rbegin(), context_stack_.rend()));
    }
    const Node rendered = scope.render_without_effects();
    if (scope.pending_work().has_value() && !scope.pending_work()->is_complete()) {
      if (!pending_work_flags_.empty() && pending_work_flags_.back() != nullptr) {
        *pending_work_flags_.back() = true;
      } else {
        FailureReporter::shared().report_recoverable(
            "render_to_string: a component suspended where no Suspense boundary can show a "
            "fallback, and was left empty");
      }
    }
    if (context_stack_.empty()) {
      write_node(rendered, &scope);
      return;
    }
    // Context entries enclosing this component stay on its scope; its
    // rendered children inherit only context nodes inside its own output
    // and reach the outer entries through the scope chain.
    struct RestoreContext {
      std::vector<ContextEntry>& stack;
      std::vector<ContextEntry> outer_context;
      ~RestoreContext() { stack = std::move(outer_context); }
    } restore_context{context_stack_,
                      std::exchange(context_stack_, std::vector<ContextEntry>{})};
    write_node(rendered, &scope);
  }

  // The children are rendered first; when any component below is
  // still waiting, the fallback goes out instead. Markers around
  // either say which one the markup holds.
  void write_suspense(const SuspenseNode& suspense_node, ComponentScope* enclosing_scope) {
    // Inside a text-only element no markers are written, so a newline
    // guard still applies to whichever side goes out.
    const bool guard_before = joins_text_ && newline_guard_pending_;
    std::string outer_output = std::exchange(output_, {});
    previous_was_text_ = false;
    newline_guard_pending_ = guard_before;
    bool suspended = false;
    pending_work_flags_.push_back(&suspended);
    write_children(suspense_node.children, enclosing_scope);
    pending_work_flags_.pop_back();
    const std::string content = std::exchange(output_, std::move(outer_output));

    write_marker(suspended ? SUSPENSE_FALLBACK_MARKER : SUSPENSE_CONTENT_MARKER);
    if (suspended) {
      previous_was_text_ = false;
      newline_guard_pending_ = guard_before;
      // A boundary has no one above it to suspend a fallback for.
      pending_work_flags_.push_back(nullptr);
      if (suspense_node.fallback != nullptr) {
        write_node(*suspense_node.fallback, enclosing_scope);
      }
      pending_work_flags_.pop_back();
    } else {
      output_ += content;
    }
    write_marker(SUSPENSE_END_MARKER);
    previous_was_text_ = false;
    newline_guard_pending_ = false;
  }

  // A comment inside a text-only element would be part of its text.
  void write_marker(std::string_view marker) {
    if (joins_text_) {
      return;
    }
    output_ += "<!--";
    output_ += marker;
    output_ += "-->";
  }

  void write_text(const std::string& text_content) {
    if (text_content.empty()) {
      return;
    }
    if (previous_was_text_ && !joins_text_) {
      output_ += "<!---->";
    }
    if (newline_guard_pending_ && text_content.front() == '\n') {
      output_ += '\n';
    }
    newline_guard_pending_ = false;
    if (writes_raw_text_) {
      output_ += text_content;
    } else {
      append_escaped(text_content, false);
    }
    previous_was_text_ = true;
  }

  // One run of text with no separators. Raw text is defused only once
  // the whole run is known, since a closing tag can span two nodes.
  void write_text_only_content(const ElementNode& element_node,
                               ComponentScope* enclosing_scope, bool raw) {
    std::string outer_output = std::exchange(output_, {});
    joins_text_ = true;
    writes_raw_text_ = raw;
    write_children(element_node.children, enclosing_scope);
    joins_text_ = false;
    writes_raw_text_ = false;
    std::string content = std::exchange(output_, std::move(outer_output));
    output_ += raw ? defuse_raw_text(std::move(content), element_node.tag_name) : content;
  }

  void write_element(const ElementNode& element_node, ComponentScope* enclosing_scope) {
    if (!is_valid_tag_name(element_node.tag_name)) {
      report_dropped("an element", element_node.tag_name);
      return;
    }
    // The parser decides: an svg or math tag opens foreign content
    // whatever namespace the app gave it, and inside it all is foreign.
    const bool opens_foreign_content =
        is_tag(element_node.tag_name, "svg") || is_tag(element_node.tag_name, "math");
    const std::optional<std::string> element_namespace =
        foreign_namespace_.has_value()
            ? foreign_namespace_
            : resolve_namespace(element_node.tag_name,
                                opens_foreign_content ? std::nullopt : element_node.namespace_uri,
                                std::nullopt);
    const Attribute* content_value = nullptr;
    output_ += '<';
    output_ += element_node.tag_name;
    for (const Attribute& attribute : element_node.attributes) {
      if (attribute.name == "value" && attribute.value.has_value() &&
          takes_value_as_content(element_node.tag_name, element_namespace)) {
        content_value = &attribute;
        continue;
      }
      if (!is_valid_name(attribute.name)) {
        report_dropped("an attribute", attribute.name);
        continue;
      }
      output_ += ' ';
      output_ += attribute.name;
      if (attribute.value.has_value()) {
        output_ += "=\"";
        append_escaped(*attribute.value, true);
        output_ += '"';
      }
    }
    output_ += '>';
    previous_was_text_ = false;
    if (is_void_element(element_node.tag_name, element_namespace)) {
      newline_guard_pending_ = false;
      return;
    }

    const std::optional<std::string> outer_namespace = std::exchange(
        foreign_namespace_, namespace_for_children(element_node.tag_name, element_namespace));
    newline_guard_pending_ = drops_leading_newline(element_node.tag_name, element_namespace);
    if (content_value != nullptr) {
      write_text(*content_value->value);
    } else if (is_text_only_element(element_node.tag_name, element_namespace)) {
      write_text_only_content(element_node, enclosing_scope,
                              is_raw_text_element(element_node.tag_name, element_namespace));
    } else {
      write_children(element_node.children, enclosing_scope);
    }
    foreign_namespace_ = outer_namespace;
    newline_guard_pending_ = false;
    output_ += "</";
    output_ += element_node.tag_name;
    output_ += '>';
    previous_was_text_ = false;
  }

  static void report_dropped(std::string_view what, const std::string& name) {
    FailureReporter::shared().report_recoverable("render_to_string left out " + std::string{what} +
                             " with an unusable name: " + name);
  }

  void append_escaped(const std::string& value, bool is_attribute) {
    for (const char character : value) {
      switch (character) {
        case '&':
          output_ += "&amp;";
          break;
        case '<':
          output_ += "&lt;";
          break;
        case '>':
          output_ += "&gt;";
          break;
        case '"':
          if (is_attribute) {
            output_ += "&quot;";
          } else {
            output_ += character;
          }
          break;
        default:
          output_ += character;
      }
    }
  }

  std::string output_;
  // One flag per boundary being rendered, innermost last; a component
  // that ends its render suspended sets the innermost. Null marks a
  // fallback, where suspend() is not allowed.
  std::vector<bool*> pending_work_flags_;
  // Enclosing context node entries, outermost first; pushed on enter
  // and popped on leave so sibling subtrees do not see each other.
  std::vector<ContextEntry> context_stack_;
  bool previous_was_text_{false};
  bool newline_guard_pending_{false};
  // What the enclosing element hands down, and how its text is written.
  std::optional<std::string> foreign_namespace_;
  bool joins_text_{false};
  bool writes_raw_text_{false};
};

}  // namespace

std::string render_to_string(const Node& node) {
  ServerWriter writer;
  writer.write_node(node, nullptr);
  return writer.finish();
}

}  // namespace graft

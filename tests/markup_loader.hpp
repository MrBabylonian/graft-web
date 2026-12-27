#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "fake_dom.hpp"

namespace graft::test {

// Parses the markup the server renderer emits into the fake dom the
// way an HTML parser would: elements, text with its entities
// decoded, comments as separate nodes, void and raw-text elements.
// It accepts only that subset; anything else is a test bug.
class MarkupLoader {
 public:
  MarkupLoader(FakeDom& dom, DomNodeId host) : dom_{dom}, open_{host} {}

  bool load(std::string_view markup) {
    markup_ = markup;
    while (position_ < markup_.size()) {
      if (markup_.substr(position_).starts_with("<!--")) {
        const std::size_t end = markup_.find("-->", position_ + 4);
        if (end == std::string_view::npos) {
          return false;
        }
        attach(dom_.create_comment(markup_.substr(position_ + 4, end - position_ - 4)));
        position_ = end + 3;
      } else if (markup_.substr(position_).starts_with("</")) {
        const std::size_t end = markup_.find('>', position_);
        if (end == std::string_view::npos || open_.size() <= 1) {
          return false;
        }
        open_.pop_back();
        namespaces_.pop_back();
        position_ = end + 1;
      } else if (markup_[position_] == '<') {
        if (!load_start_tag()) {
          return false;
        }
      } else {
        const std::size_t end = markup_.find('<', position_);
        const std::string_view raw =
            markup_.substr(position_, end == std::string_view::npos ? end : end - position_);
        const std::string text = decode(raw);
        if (!text.empty()) {
          attach(*dom_.create_text(text));
        }
        position_ += raw.size();
      }
    }
    return open_.size() == 1;
  }

 private:
  static constexpr std::string_view svg_namespace = "http://www.w3.org/2000/svg";

  static bool is_void(std::string_view tag) {
    constexpr std::array<std::string_view, 14> void_tags = {
        "area", "base", "br",   "col",   "embed", "hr",  "img",
        "input", "link", "meta", "param", "source", "track", "wbr"};
    return std::find(void_tags.begin(), void_tags.end(), tag) != void_tags.end();
  }

  static std::string decode(std::string_view raw) {
    std::string decoded;
    for (std::size_t index = 0; index < raw.size(); ++index) {
      if (raw[index] == '&') {
        for (const auto& [entity, replacement] :
             std::array<std::pair<std::string_view, char>, 4>{{{"&amp;", '&'},
                                                                {"&lt;", '<'},
                                                                {"&gt;", '>'},
                                                                {"&quot;", '"'}}}) {
          if (raw.substr(index).starts_with(entity)) {
            decoded += replacement;
            index += entity.size() - 1;
            break;
          }
        }
      } else {
        decoded += raw[index];
      }
    }
    return decoded;
  }

  void attach(DomNodeId node) { (void)dom_.append_child(open_.back(), node); }

  bool load_start_tag() {
    ++position_;
    std::size_t name_end = position_;
    while (name_end < markup_.size() && (std::isalnum(static_cast<unsigned char>(markup_[name_end])) ||
                                         markup_[name_end] == '-')) {
      ++name_end;
    }
    const std::string tag{markup_.substr(position_, name_end - position_)};
    position_ = name_end;

    std::optional<std::string> element_namespace = namespaces_.empty() ? std::nullopt : namespaces_.back();
    if (tag == "svg") {
      element_namespace = std::string{svg_namespace};
    }
    const DomNodeId element = *dom_.create_element(
        tag, element_namespace.has_value() ? std::optional<std::string_view>{*element_namespace}
                                           : std::nullopt);

    while (position_ < markup_.size() && markup_[position_] != '>') {
      if (markup_[position_] == ' ') {
        ++position_;
        continue;
      }
      std::size_t attribute_end = position_;
      while (attribute_end < markup_.size() && markup_[attribute_end] != '=' &&
             markup_[attribute_end] != ' ' && markup_[attribute_end] != '>') {
        ++attribute_end;
      }
      const std::string attribute_name{markup_.substr(position_, attribute_end - position_)};
      position_ = attribute_end;
      if (position_ < markup_.size() && markup_[position_] == '=') {
        const std::size_t value_end = markup_.find('"', position_ + 2);
        (void)dom_.set_attribute(element, attribute_name,
                                 decode(markup_.substr(position_ + 2, value_end - position_ - 2)));
        position_ = value_end + 1;
      } else {
        (void)dom_.set_boolean_attribute(element, attribute_name, true);
      }
    }
    ++position_;
    attach(element);

    if (is_void(tag) && !element_namespace.has_value()) {
      return true;
    }
    open_.push_back(element);
    namespaces_.push_back(element_namespace);
    if (tag == "script" || tag == "style") {
      const std::string closing = "</" + tag + ">";
      const std::size_t end = markup_.find(closing, position_);
      if (end == std::string_view::npos) {
        return false;
      }
      if (end > position_) {
        attach(*dom_.create_text(markup_.substr(position_, end - position_)));
      }
      position_ = end;
    }
    return true;
  }

  FakeDom& dom_;
  std::string_view markup_;
  std::size_t position_{0};
  std::vector<DomNodeId> open_;
  std::vector<std::optional<std::string>> namespaces_;
};

// Loads markup under host; false means the markup was not in the
// supported subset.
inline bool load_markup(FakeDom& dom, DomNodeId host, std::string_view markup) {
  return MarkupLoader{dom, host}.load(markup);
}

}  // namespace graft::test

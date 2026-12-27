#pragma once

#include <cstddef>
#include <expected>
#include <functional>
#include <iterator>
#include <initializer_list>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "graft/builder.hpp"
#include "graft/dom.hpp"
#include "graft/event.hpp"

namespace graft {

// Percent-encoding for path segments and query values. Only the
// characters that would break URL structure are escaped; unlike a
// full RFC 3986 encoder this leaves ! $ & ' ( ) * + , ; = free.
inline std::string encode_url_component(std::string_view text) {
  static constexpr std::string_view kUnreserved =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789"
      "-._~";
  static constexpr std::string_view kHexDigits = "0123456789ABCDEF";
  std::string encoded;
  for (const unsigned char byte : text) {
    if (kUnreserved.find(static_cast<char>(byte)) != std::string_view::npos) {
      encoded.push_back(static_cast<char>(byte));
    } else {
      encoded.push_back('%');
      encoded.push_back(kHexDigits[byte >> 4]);
      encoded.push_back(kHexDigits[byte & 0x0F]);
    }
  }
  return encoded;
}

inline std::string decode_url_component(std::string_view text) {
  const auto hex_value = [](const char character) -> std::optional<int> {
    if (character >= '0' && character <= '9') {
      return std::optional<int>{static_cast<int>(character - '0')};
    }
    if (character >= 'a' && character <= 'f') {
      return std::optional<int>{static_cast<int>(character - 'a' + 10)};
    }
    if (character >= 'A' && character <= 'F') {
      return std::optional<int>{static_cast<int>(character - 'A' + 10)};
    }
    return std::optional<int>{std::nullopt};
  };
  std::string decoded;
  for (std::size_t index = 0; index < text.size(); ++index) {
    if (text[index] == '%' && index + 2 < text.size()) {
      const std::optional<int> high = hex_value(text[index + 1]);
      const std::optional<int> low = hex_value(text[index + 2]);
      if (high.has_value() && low.has_value()) {
        decoded.push_back(static_cast<char>(*high * 16 + *low));
        index += 2;
      } else {
        decoded.push_back('%');
      }
    } else {
      decoded.push_back(text[index]);
    }
  }
  return decoded;
}

// Joins "name=value" pairs, encoding both. An empty list yields an
// empty string, which callers treat as "no query".
inline std::string encode_query(std::initializer_list<std::pair<std::string_view, std::string_view>>
                                    pairs) {
  std::string query;
  for (const auto& [name, value] : pairs) {
    if (!query.empty()) {
      query += '&';
    }
    query += encode_url_component(name);
    query += '=';
    query += encode_url_component(value);
  }
  return query;
}

// Makes a chain of same-signature lambdas into one visitor, for
// std::visit over route variants.
template <typename... Lambdas>
struct Overloaded : Lambdas... {
  using Lambdas::operator()...;
};
template <typename... Lambdas>
Overloaded(Lambdas... lambdas) -> Overloaded<Lambdas...>;

// Result of matching a path against one pattern: which pattern
// matched (so from_match can dispatch on it) and the raw (still
// percent-encoded) parameter values.
struct RouteMatch {
  std::string_view pattern;
  std::map<std::string, std::string> parameters;

  bool operator==(const RouteMatch&) const = default;
};

enum class RouteErrorKind {
  NoMatch,
  ParameterParseFailed
};

class RouteError final {
 public:
  RouteError(RouteErrorKind kind, std::string message)
      : kind_(kind), message_(std::move(message)) {}

  [[nodiscard]] RouteErrorKind kind() const noexcept { return kind_; }
  [[nodiscard]] const std::string& message() const noexcept { return message_; }

 private:
  RouteErrorKind kind_;
  std::string message_;
};

// Matches paths against one URL pattern: static segments, ":name"
// parameters that match exactly one segment, and a trailing "*name"
// splat that matches the rest of the path. Leading and trailing
// slashes are not significant.
class RouteMatcher {
 public:
  explicit RouteMatcher(std::string_view pattern) { parse_(pattern); }

  [[nodiscard]] std::string_view pattern() const noexcept { return pattern_; }

  // Splits "path?query", then matches the path. The query passes
  // through untouched.
  [[nodiscard]] std::expected<RouteMatch, RouteError> match(
      std::string_view path_and_query) const {
    const std::size_t query_start = path_and_query.find('?');
    const std::string_view path =
        query_start == std::string_view::npos ? path_and_query
                                              : path_and_query.substr(0, query_start);
    return match_path(path);
  }

  [[nodiscard]] std::expected<RouteMatch, RouteError> match_path(
      std::string_view path) const {
    std::vector<std::string_view> parts;
    std::string_view remaining = path;
    while (!remaining.empty() && remaining.front() == '/') {
      remaining.remove_prefix(1);
    }
    if (remaining.size() > 1 && remaining.back() == '/') {
      remaining.remove_suffix(1);
    }
    std::size_t start = 0;
    while (true) {
      const std::size_t slash = remaining.find('/', start);
      parts.push_back(
          slash == std::string_view::npos ? remaining.substr(start)
                                          : remaining.substr(start, slash - start));
      if (slash == std::string_view::npos) {
        break;
      }
      start = slash + 1;
    }

    const bool has_splat = !segments_.empty() && segments_.back().kind == Segment::Kind::Splat;
    const std::size_t fixed_count = has_splat ? segments_.size() - 1 : segments_.size();
    if (parts.size() < fixed_count || (!has_splat && parts.size() != fixed_count)) {
      return std::unexpected{
          RouteError{RouteErrorKind::NoMatch, "path does not match pattern"}};
    }
    RouteMatch match;
    match.pattern = pattern_;
    for (std::size_t index = 0; index < fixed_count; ++index) {
      const Segment& segment = segments_[index];
      if (segment.kind == Segment::Kind::Static) {
        if (segment.name != parts[index]) {
          return std::unexpected{
              RouteError{RouteErrorKind::NoMatch, "path does not match pattern"}};
        }
      } else {
        match.parameters[std::string{segment.name}] = std::string{parts[index]};
      }
    }
    if (has_splat) {
      std::string splat_value;
      for (std::size_t index = fixed_count; index < parts.size(); ++index) {
        if (!splat_value.empty()) {
          splat_value += '/';
        }
        splat_value += parts[index];
      }
      match.parameters[std::string{segments_.back().name}] = splat_value;
    }
    return match;
  }

 private:
  struct Segment {
    enum class Kind { Static, Parameter, Splat };
    Kind kind;
    // The static text, or the parameter/wildcard name.
    std::string_view name;
  };

  void parse_(std::string_view pattern) {
    pattern_ = pattern;
    std::string_view remaining = pattern;
    while (!remaining.empty() && remaining.front() == '/') {
      remaining.remove_prefix(1);
    }
    if (!remaining.empty() && remaining.back() == '/') {
      remaining.remove_suffix(1);
    }
    if (remaining.empty()) {
      segments_.push_back(Segment{Segment::Kind::Static, ""});
      return;
    }
    std::size_t start = 0;
    while (true) {
      const std::size_t slash = remaining.find('/', start);
      const std::string_view part =
          slash == std::string_view::npos ? remaining.substr(start)
                                          : remaining.substr(start, slash - start);
      if (!part.empty()) {
        if (part.starts_with("*")) {
          segments_.push_back(Segment{Segment::Kind::Splat, part.substr(1)});
        } else if (part.starts_with(":")) {
          segments_.push_back(Segment{Segment::Kind::Parameter, part.substr(1)});
        } else {
          segments_.push_back(Segment{Segment::Kind::Static, part});
        }
      }
      if (slash == std::string_view::npos) {
        break;
      }
      start = slash + 1;
    }
  }

  std::string pattern_;
  std::vector<Segment> segments_;
};

// The base of a user-defined route type: a std::variant of route
// structs plus one URL pattern per alternative, bound by index. The
// first pattern that matches a path wins. Example:
//
//   struct Home {};
//   struct User { std::string id; };
//   struct NotFound {};
//
//   struct Routes : graft::RouteSet<Routes, Home, User, NotFound> {
//     static constexpr std::string_view patterns[] = {"/", "/user/:id", "/not-found"};
//
//     explicit Routes(variant_type value) : RouteSet(std::move(value)) {}
//
//     static Routes from_match(const RouteMatch& match) {
//       if (match.pattern == "/user/:id") {
//         return Routes{User{graft::decode_url_component(
//             match.parameters.at("id"))}};
//       }
//       return Routes{Home{}};
//     }
//
//     static std::string path_of(const Routes& route) {
//       return std::visit(graft::Overloaded{
//           [](const Home&) { return std::string{"/"}; },
//           [](const User& user) {
//             return "/user/" + graft::encode_url_component(user.id);
//           },
//           [](const NotFound&) { return std::string{"/not-found"}; },
//       }, route.as_variant());
//     }
//   };
//
// Parameter decoding and path serialization live in the user's
// from_match/path_of because the field types are theirs. The
// fallback route — used when nothing matches — is the last entry by
// convention (here NotFound).
template <typename Derived, typename... Alternatives>
class RouteSet {
 public:
  using variant_type = std::variant<Alternatives...>;

  [[nodiscard]] static std::span<const RouteMatcher> matchers() {
    return build_matcher_table(std::index_sequence_for<Alternatives...>{});
  }

  static Derived from_match(const RouteMatch& match);

  static Derived fallback() {
    return Derived{variant_type{std::in_place_index<(sizeof...(Alternatives) - 1)>}};
  }

  [[nodiscard]] const variant_type& as_variant() const noexcept { return value_; }

  bool operator==(const RouteSet&) const = default;

 protected:
  explicit RouteSet(variant_type value) : value_(std::move(value)) {}

  variant_type value_;

 private:
  template <std::size_t... Indices>
  static std::span<const RouteMatcher> build_matcher_table(std::index_sequence<Indices...>) {
    static const std::vector<RouteMatcher> matcher_table{
        RouteMatcher{Derived::patterns[Indices]}...};
    return {matcher_table.data(), sizeof...(Indices)};
  }
};

// The contract a route type provides. RouteSet gives matchers(),
// fallback(), and path_of(); the user supplies from_match and the
// static path_of.
template <typename Routes>
concept RouteContract = requires {
  { Routes::matchers() } -> std::same_as<std::span<const RouteMatcher>>;
  { Routes::from_match(RouteMatch{}) } -> std::same_as<Routes>;
  { Routes::fallback() } -> std::same_as<Routes>;
  { Routes::path_of(std::declval<const Routes&>()) } -> std::same_as<std::string>;
};

// Parses "path?query" against the route table. When no pattern
// matches, the route type's fallback route is used.
template <RouteContract Routes>
std::expected<Routes, RouteError> match_route(std::string_view path_and_query) {
  for (const RouteMatcher& matcher : Routes::matchers()) {
    std::expected<RouteMatch, RouteError> match = matcher.match(path_and_query);
    if (match.has_value()) {
      return Routes::from_match(std::move(*match));
    }
  }
  return Routes::fallback();
}

// Appends "?query" to an already-encoded path when the query is set.
inline std::string compose_path_with_query(std::string_view path,
                                           std::optional<std::string_view> query) {
  std::string composed{path};
  if (query.has_value() && !query->empty()) {
    composed += '?';
    composed += *query;
  }
  return composed;
}

// A navigable history surface built on the abstract Dom. One
// instance is shared by the router and every Link; the browser
// implementation delegates to the browser History API.
class UrlHistory {
 public:
  explicit UrlHistory(Dom& dom) : dom_(&dom) {}

  [[nodiscard]] Dom& dom() const noexcept { return *dom_; }

  void push(std::string_view path_and_query) const { dom_->push_history(path_and_query); }

  void replace(std::string_view path_and_query) const { dom_->replace_history(path_and_query); }

  void back() const { dom_->go_history(-1); }

  void forward() const { dom_->go_history(1); }

  // The current location as "path?query"; empty when the Dom has no
  // location (a fresh fake Dom, or a failed read).
  [[nodiscard]] std::string current_path() const {
    const std::expected<std::string, DomError> url = dom_->current_url();
    return url.has_value() ? std::move(url).value() : std::string{};
  }

  template <RouteContract Routes>
  void push_route(const Routes& route) const {
    dom_->push_history(Routes::path_of(route));
  }

  template <RouteContract Routes>
  void replace_route(const Routes& route) const {
    dom_->replace_history(Routes::path_of(route));
  }

 private:
  Dom* dom_;
};

// Navigates to routes of one type. use_navigate hands one of these
// out; call it with a route.
template <RouteContract Routes>
class RouteHistory {
 public:
  explicit RouteHistory(const UrlHistory& history) : history_(&history) {}

  void operator()(const Routes& route) const { history_->push_route(route); }

 private:
  const UrlHistory* history_;
};

// An anchor rendering its route's path as href. Every click
// navigates through the history API and suppresses the browser's
// own navigation, so the wasm app never reloads. The event layer
// does not expose modifier or button state yet, so ctrl/shift
// clicks cannot keep the browser's new-tab behavior.
template <RouteContract Routes>
Node link(const UrlHistory& history, const Routes& route, std::vector<Node> children) {
  const std::string href = Routes::path_of(route);
  return element("a")
      .attribute("href", href)
      .event("click", [history, route](Event& event) {
        event.prevent_default();
        history.push_route(route);
      })
      .child(text_node(""))
      .build();
}

}  // namespace graft
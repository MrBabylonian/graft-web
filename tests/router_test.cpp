#include <gtest/gtest.h>

#include <string>
#include <variant>
#include <vector>

#include "graft/builder.hpp"
#include "graft/router.hpp"
#include "tests/fake_dom.hpp"

using namespace graft;

namespace {

struct Home {
  bool operator==(const Home&) const = default;
};
struct User {
  std::string id;
  bool operator==(const User&) const = default;
};
struct Files {
  std::string path;
  bool operator==(const Files&) const = default;
};
struct NotFound {
  bool operator==(const NotFound&) const = default;
};

struct Routes : RouteSet<Routes, Home, User, Files, NotFound> {
  static constexpr std::string_view patterns[] = {"/", "/user/:id", "/files/*path", "/not-found"};

  explicit Routes(variant_type value) : RouteSet(std::move(value)) {}

  bool operator==(const Routes& other) const = default;

  static Routes from_match(const RouteMatch& match) {
    if (match.pattern == "/user/:id") {
      return Routes{User{decode_url_component(match.parameters.at("id"))}};
    }
    if (match.pattern == "/files/*path") {
      std::string decoded_path;
      std::string_view remaining = match.parameters.at("path");
      std::size_t start = 0;
      while (true) {
        const std::size_t slash = remaining.find('/', start);
        if (!decoded_path.empty()) {
          decoded_path += '/';
        }
        decoded_path += decode_url_component(
            slash == std::string_view::npos ? remaining.substr(start)
                                            : remaining.substr(start, slash - start));
        if (slash == std::string_view::npos) {
          break;
        }
        start = slash + 1;
      }
      return Routes{Files{std::move(decoded_path)}};
    }
    if (match.pattern == "/not-found") {
      return Routes{NotFound{}};
    }
    return Routes{Home{}};
  }

  static std::string path_of(const Routes& route) {
    return std::visit(Overloaded{
                          [](const Home&) { return std::string{"/"}; },
                          [](const User& user) {
                            return "/user/" + encode_url_component(user.id);
                          },
                          [](const Files& files) {
                            std::string encoded;
                            std::size_t start = 0;
                            while (true) {
                              const std::size_t slash = files.path.find('/', start);
                              if (!encoded.empty()) {
                                encoded += '/';
                              }
                              encoded += encode_url_component(
                                  slash == std::string::npos ? files.path.substr(start)
                                                             : files.path.substr(start, slash - start));
                              if (slash == std::string::npos) {
                                break;
                              }
                              start = slash + 1;
                            }
                            return "/files/" + encoded;
                          },
                          [](const NotFound&) { return std::string{"/not-found"}; },
                      },
                      route.as_variant());
  }
};


std::string attribute_of(const ElementNode& element_node, std::string_view name) {
  for (const Attribute& attribute : element_node.attributes) {
    if (attribute.name == name) {
      return attribute.value.value_or("");
    }
  }
  return "";
}

}  // namespace

TEST(RouteMatcher, MatchesStaticPattern) {
  const RouteMatcher matcher{"/about"};
  const std::expected<RouteMatch, RouteError> match = matcher.match("/about");
  ASSERT_TRUE(match.has_value());
  EXPECT_EQ(match->pattern, "/about");
  EXPECT_TRUE(match->parameters.empty());
}

TEST(RouteMatcher, TrailingSlashesAreNotSignificant) {
  const RouteMatcher matcher{"/about"};
  EXPECT_TRUE(matcher.match("/about/").has_value());
  EXPECT_TRUE(RouteMatcher{"/"}.match("/").has_value());
  EXPECT_TRUE(RouteMatcher{"/"}.match("").has_value());
}

TEST(RouteMatcher, BindsParametersAndIgnoresQuery) {
  const RouteMatcher matcher{"/user/:id"};
  const std::expected<RouteMatch, RouteError> match = matcher.match("/user/42?tab=posts");
  ASSERT_TRUE(match.has_value());
  EXPECT_EQ(match->parameters.at("id"), "42");
  EXPECT_EQ(match->parameters.size(), 1);
}

TEST(RouteMatcher, BindsTrailingSplatWithRestOfPath) {
  const RouteMatcher matcher{"/files/*path"};
  const std::expected<RouteMatch, RouteError> match = matcher.match("/files/a/b/c.txt");
  ASSERT_TRUE(match.has_value());
  EXPECT_EQ(match->parameters.at("path"), "a/b/c.txt");
}

TEST(RouteMatcher, RejectsWrongSegmentCountAndStaticMismatch) {
  EXPECT_EQ(RouteMatcher{"/user/:id"}.match("/user").error().kind(),
            RouteErrorKind::NoMatch);
  EXPECT_EQ(RouteMatcher{"/user/:id"}.match("/user/1/extra").error().kind(),
            RouteErrorKind::NoMatch);
  EXPECT_EQ(RouteMatcher{"/about"}.match("/about-us").error().kind(),
            RouteErrorKind::NoMatch);
}

TEST(RouteSet, MatchesEachPatternInTable) {
  const std::expected<Routes, RouteError> home = match_route<Routes>("/");
  ASSERT_TRUE(home.has_value());
  EXPECT_TRUE(std::holds_alternative<Home>(home->as_variant()));

  const std::expected<Routes, RouteError> user = match_route<Routes>("/user/42");
  ASSERT_TRUE(user.has_value());
  EXPECT_EQ(std::get<User>(user->as_variant()).id, "42");

  const std::expected<Routes, RouteError> files =
      match_route<Routes>("/files/docs/readme.md");
  ASSERT_TRUE(files.has_value());
  EXPECT_EQ(std::get<Files>(files->as_variant()).path, "docs/readme.md");
}

TEST(RouteSet, RoundTripsParameterisedPatterns) {
  const Routes user_route{User{"ada lovelace"}};
  const std::string user_path = Routes::path_of(user_route);
  EXPECT_EQ(user_path, "/user/ada%20lovelace");
  const std::expected<Routes, RouteError> parsed = match_route<Routes>(user_path);
  ASSERT_TRUE(parsed.has_value());
  EXPECT_EQ(*parsed, Routes{User{"ada lovelace"}});

  const Routes files_route{Files{"a/b c.txt"}};
  const std::string files_path = Routes::path_of(files_route);
  EXPECT_EQ(files_path, "/files/a/b%20c.txt");
  const std::expected<Routes, RouteError> parsed_files = match_route<Routes>(files_path);
  ASSERT_TRUE(parsed_files.has_value());
  EXPECT_EQ(*parsed_files, Routes{Files{"a/b c.txt"}});
}

TEST(RouteSet, FallsBackToLastEntryOnMiss) {
  const std::expected<Routes, RouteError> route = match_route<Routes>("/no/such/page");
  ASSERT_TRUE(route.has_value());
  EXPECT_TRUE(std::holds_alternative<NotFound>(route->as_variant()));
  EXPECT_EQ(Routes::path_of(*route), "/not-found");
}

TEST(RouteSet, FallbackIsTheLastEntry) {
  const Routes fallback = Routes::fallback();
  EXPECT_TRUE(std::holds_alternative<NotFound>(fallback.as_variant()));
}

TEST(UrlComponent, RoundTripsThroughEncoding) {
  EXPECT_EQ(encode_url_component("a b/c"), "a%20b%2Fc");
  EXPECT_EQ(decode_url_component("a%20b%2Fc"), "a b/c");
  EXPECT_EQ(decode_url_component("plain+text"), "plain+text");
  EXPECT_EQ(encode_query({{"q", "a b"}, {"page", "2"}}), "q=a%20b&page=2");
}

TEST(DomLocation, NotifiesSubscribersAndRemovesThem) {
  test::FakeDom dom;
  int first_calls = 0;
  int second_calls = 0;
  const LocationListenerId first_id =
      dom.add_location_listener([&] { ++first_calls; });
  const LocationListenerId second_id =
      dom.add_location_listener([&] { ++second_calls; });

  dom.notify_location_changed();
  EXPECT_EQ(first_calls, 1);
  EXPECT_EQ(second_calls, 1);

  dom.remove_location_listener(first_id);
  dom.notify_location_changed();
  EXPECT_EQ(first_calls, 1);
  EXPECT_EQ(second_calls, 2);

  dom.remove_location_listener(second_id);
  EXPECT_EQ(dom.location_listener_count(), 0);
}

TEST(DomLocation, ListenerRemovedDuringNotificationIsSkipped) {
  test::FakeDom dom;
  std::vector<int> call_order;
  LocationListenerId second_id{0};
  const LocationListenerId first_id = dom.add_location_listener([&] {
    call_order.push_back(1);
    dom.remove_location_listener(second_id);
  });
  second_id = dom.add_location_listener([&] { call_order.push_back(2); });
  EXPECT_EQ(first_id, LocationListenerId{1});
  EXPECT_EQ(second_id, LocationListenerId{2});

  dom.notify_location_changed();
  EXPECT_EQ(call_order, (std::vector<int>{1}));
}

TEST(DomLocation, GoHistoryNotifiesOnlyWhenPositionChanges) {
  test::FakeDom dom;
  ASSERT_TRUE(dom.push_history("/").has_value());
  ASSERT_TRUE(dom.push_history("/user/7").has_value());
  int location_changes = 0;
  dom.add_location_listener([&] { ++location_changes; });

  dom.go_history(-1);
  EXPECT_EQ(location_changes, 1);
  dom.go_history(99);
  EXPECT_EQ(location_changes, 1);
  dom.go_history(1);
  EXPECT_EQ(location_changes, 2);
}

TEST(UrlHistory, PushReplaceBackAndCurrentPathThroughDom) {
  test::FakeDom dom;
  ASSERT_TRUE(dom.push_history("/").has_value());
  const UrlHistory history{dom};
  EXPECT_EQ(history.current_path(), "/");

  history.push_route(Routes{User{"7"}});
  EXPECT_EQ(history.current_path(), "/user/7");
  EXPECT_EQ(dom.history_stack().size(), 2);

  history.replace_route(Routes{Home{}});
  EXPECT_EQ(history.current_path(), "/");
  EXPECT_EQ(dom.history_stack(), (std::vector<std::string>{"/", "/"}));

  history.push_route(Routes{Files{"docs"}});
  EXPECT_EQ(history.current_path(), "/files/docs");
  history.back();
  EXPECT_EQ(history.current_path(), "/");
  history.forward();
  EXPECT_EQ(history.current_path(), "/files/docs");
}

TEST(RouteHistory, PushesTheGivenRoute) {
  test::FakeDom dom;
  ASSERT_TRUE(dom.push_history("/").has_value());
  const UrlHistory history{dom};
  const RouteHistory<Routes> navigate{history};
  navigate(Routes{Files{"x/y"}});
  EXPECT_EQ(history.current_path(), "/files/x/y");
}

TEST(Link, RendersAnchorWithRouteHrefAndNavigatesOnClick) {
  test::FakeDom dom;
  ASSERT_TRUE(dom.push_history("/").has_value());
  const UrlHistory history{dom};
  const Node node = link(history, Routes{User{"9"}}, {text_node("Profile")});
  const auto* element_node = std::get_if<ElementNode>(&node);
  ASSERT_NE(element_node, nullptr);
  EXPECT_EQ(element_node->tag_name, "a");
  EXPECT_EQ(attribute_of(*element_node, "href"), "/user/9");

  ASSERT_EQ(element_node->event_bindings.size(), 1);
  EXPECT_EQ(element_node->event_bindings.front().event_name, "click");
  Event click_event;
  invoke_handler(element_node->event_bindings.front().handler, click_event);
  EXPECT_TRUE(click_event.is_default_prevented())
      << "a plain link click must suppress the browser's own navigation";
  EXPECT_EQ(history.current_path(), "/user/9");
}
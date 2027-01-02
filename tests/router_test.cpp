#include <gtest/gtest.h>

#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "graft/builder.hpp"
#include "graft/render.hpp"
#include "graft/router.hpp"
#include "graft/server_renderer.hpp"
#include "graft/state.hpp"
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

std::string route_label(const Routes& route) {
  return std::visit(
      Overloaded{
          [](const Home&) -> std::string { return "Home"; },
          [](const User& user) { return "User " + user.id; },
          [](const Files& files) { return "Files " + files.path; },
          [](const NotFound&) -> std::string { return "Not found"; },
      },
      route.as_variant());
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

TEST(LocationListenerRegistry, MovedFromRegistryBehavesAsEmptyRegistry) {
  LocationListenerRegistry source;
  int original_calls = 0;
  const LocationListenerId original_id =
      source.add([&original_calls] { ++original_calls; });
  EXPECT_EQ(source.size(), 1);

  LocationListenerRegistry moved(std::move(source));
  EXPECT_TRUE(source.empty());
  EXPECT_EQ(source.size(), 0);
  source.notify();
  EXPECT_EQ(original_calls, 0);

  source.remove(original_id);
  source.remove(999);
  int source_calls = 0;
  const LocationListenerId source_id = source.add([&source_calls] { ++source_calls; });
  EXPECT_EQ(source.size(), 1);
  source.notify();
  EXPECT_EQ(source_calls, 1);
  source.remove(source_id);
  EXPECT_TRUE(source.empty());
  source.notify();
  EXPECT_EQ(source_calls, 1);

  moved.notify();
  EXPECT_EQ(original_calls, 1);

  LocationListenerRegistry assigned_source;
  int assigned_original_calls = 0;
  const LocationListenerId assigned_original_id =
      assigned_source.add([&assigned_original_calls] { ++assigned_original_calls; });
  EXPECT_EQ(assigned_original_id, LocationListenerId{1});
  LocationListenerRegistry assigned;
  int assigned_old_calls = 0;
  const LocationListenerId assigned_old_id =
      assigned.add([&assigned_old_calls] { ++assigned_old_calls; });
  EXPECT_EQ(assigned_old_id, LocationListenerId{1});

  assigned = std::move(assigned_source);
  EXPECT_TRUE(assigned_source.empty());
  EXPECT_EQ(assigned_source.size(), 0);
  assigned_source.notify();
  EXPECT_EQ(assigned_original_calls, 0);

  assigned_source.remove(999);
  int assigned_source_calls = 0;
  const LocationListenerId assigned_source_id =
      assigned_source.add([&assigned_source_calls] { ++assigned_source_calls; });
  EXPECT_EQ(assigned_source.size(), 1);
  assigned_source.notify();
  EXPECT_EQ(assigned_source_calls, 1);
  assigned_source.remove(assigned_source_id);
  EXPECT_TRUE(assigned_source.empty());
  assigned_source.notify();
  EXPECT_EQ(assigned_source_calls, 1);

  assigned.notify();
  EXPECT_EQ(assigned_original_calls, 1);
  EXPECT_EQ(assigned_old_calls, 0);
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

TEST(DomLocation, RemovingUnknownListenerIdIsIgnored) {
  test::FakeDom dom;
  int calls = 0;
  const LocationListenerId listener_id =
      dom.add_location_listener([&calls] { ++calls; });

  dom.remove_location_listener(listener_id + 1);
  dom.remove_location_listener(0);
  EXPECT_EQ(dom.location_listener_count(), 1);
  dom.notify_location_changed();
  EXPECT_EQ(calls, 1);
}

TEST(DomLocation, ListenerCanRemoveItselfDuringNotification) {
  test::FakeDom dom;
  int calls = 0;
  LocationListenerId listener_id{0};
  listener_id = dom.add_location_listener([&] {
    ++calls;
    dom.remove_location_listener(listener_id);
  });

  dom.notify_location_changed();
  EXPECT_EQ(calls, 1);
  EXPECT_EQ(dom.location_listener_count(), 0);
  dom.notify_location_changed();
  EXPECT_EQ(calls, 1);
}

TEST(DomLocation, ListenerDestroyingDomDuringNotificationIsSafe) {
  auto dom = std::make_unique<test::FakeDom>();
  int first_calls = 0;
  int second_calls = 0;
  dom->add_location_listener([&dom, &first_calls] {
    ++first_calls;
    dom.reset();
  });
  dom->add_location_listener([&second_calls] { ++second_calls; });

  dom->notify_location_changed();
  EXPECT_EQ(first_calls, 1);
  EXPECT_EQ(second_calls, 0);
}

TEST(RouterHooks, UseRouteReadsCurrentRoute) {
  test::FakeDom dom;
  ASSERT_TRUE(dom.push_history("/user/42").has_value());
  const DomNodeId host = *dom.create_element("main", std::nullopt);
  std::optional<Routes> seen;
  auto root = RenderRoot::create(
      dom,
      component_of([&seen] {
        seen = use_route<Routes>();
        return text_node("view");
      }),
      host);
  ASSERT_TRUE(root.has_value());
  ASSERT_TRUE(seen.has_value());
  EXPECT_EQ(*seen, Routes{User{"42"}});
}

TEST(RouterHooks, UseRouteFallsBackForUnknownPath) {
  test::FakeDom dom;
  ASSERT_TRUE(dom.push_history("/missing").has_value());
  const DomNodeId host = *dom.create_element("main", std::nullopt);
  std::optional<Routes> seen;
  auto root = RenderRoot::create(
      dom,
      component_of([&seen] {
        seen = use_route<Routes>();
        return text_node("view");
      }),
      host);
  ASSERT_TRUE(root.has_value());
  ASSERT_TRUE(seen.has_value());
  EXPECT_EQ(*seen, Routes{NotFound{}});
}

TEST(RouterHooks, UseRouteFallsBackWhenCurrentUrlFails) {
  test::FakeDom dom;
  const DomNodeId host = *dom.create_element("main", std::nullopt);
  std::optional<Routes> seen;
  auto root = RenderRoot::create(
      dom,
      component_of([&seen] {
        seen = use_route<Routes>();
        return text_node("view");
      }),
      host);
  ASSERT_TRUE(root.has_value());
  ASSERT_TRUE(seen.has_value());
  EXPECT_EQ(*seen, Routes{NotFound{}});
}

TEST(RouterHooks, UseRouteFallsBackWhenInjectedCurrentUrlFails) {
  test::FakeDom dom;
  ASSERT_TRUE(dom.push_history("/user/42").has_value());
  dom.fail_next_current_url(
      DomError{DomErrorKind::HistoryOperationFailed, "current url unavailable"});
  const DomNodeId host = *dom.create_element("main", std::nullopt);
  std::optional<Routes> seen;
  auto root = RenderRoot::create(
      dom,
      component_of([&seen] {
        seen = use_route<Routes>();
        return text_node("view");
      }),
      host);
  ASSERT_TRUE(root.has_value());
  ASSERT_TRUE(seen.has_value());
  EXPECT_EQ(*seen, Routes{NotFound{}});
  const std::expected<std::string, DomError> current_url = dom.current_url();
  ASSERT_TRUE(current_url.has_value());
  EXPECT_EQ(*current_url, "/user/42");
}

TEST(RouterHooks, LocationSubscriptionMoveAndReset) {
  test::FakeDom dom;
  int first_calls = 0;
  int second_calls = 0;
  int third_calls = 0;
  const LocationListenerId first_id =
      dom.add_location_listener([&first_calls] { ++first_calls; });
  const LocationListenerId second_id =
      dom.add_location_listener([&second_calls] { ++second_calls; });
  const LocationListenerId third_id =
      dom.add_location_listener([&third_calls] { ++third_calls; });

  LocationSubscription first{dom, first_id};
  LocationSubscription second{dom, second_id};
  LocationSubscription third{dom, third_id};
  LocationSubscription moved{std::move(second)};
  EXPECT_EQ(dom.location_listener_count(), 3);
  dom.notify_location_changed();
  EXPECT_EQ(first_calls, 1);
  EXPECT_EQ(second_calls, 1);
  EXPECT_EQ(third_calls, 1);

  first = std::move(third);
  EXPECT_EQ(dom.location_listener_count(), 2);
  dom.notify_location_changed();
  EXPECT_EQ(first_calls, 1);
  EXPECT_EQ(second_calls, 2);
  EXPECT_EQ(third_calls, 2);

  first.reset();
  EXPECT_EQ(dom.location_listener_count(), 1);
  moved.reset();
  EXPECT_EQ(dom.location_listener_count(), 0);
}

TEST(RouterHooks, LocationChangeRerendersAndKeepsState) {
  test::FakeDom dom;
  ASSERT_TRUE(dom.push_history("/").has_value());
  const DomNodeId host = *dom.create_element("main", std::nullopt);
  std::optional<Routes> seen;
  std::optional<State<int>> state;
  int render_count = 0;
  auto root = RenderRoot::create(
      dom,
      component_of([&seen, &state, &render_count] {
        ++render_count;
        state = use_state<int>(5);
        seen = use_route<Routes>();
        return text_node("view");
      }),
      host);
  ASSERT_TRUE(root.has_value());
  ASSERT_TRUE(seen.has_value());
  EXPECT_EQ(*seen, Routes{Home{}});
  ASSERT_TRUE(state.has_value());
  EXPECT_EQ(render_count, 1);
  EXPECT_EQ(state->get(), 5);
  EXPECT_EQ(dom.location_listener_count(), 1);

  state->set(9);
  EXPECT_EQ(render_count, 2);
  EXPECT_EQ(state->get(), 9);
  EXPECT_EQ(dom.location_listener_count(), 1);

  const UrlHistory history{dom};
  ASSERT_TRUE(history.push_route(Routes{User{"7"}}).has_value());
  EXPECT_EQ(render_count, 3);
  EXPECT_EQ(*seen, Routes{User{"7"}});
  EXPECT_EQ(state->get(), 9);
  EXPECT_EQ(dom.location_listener_count(), 1);
}

TEST(RouterHooks, BackAndForwardUpdateRoute) {
  test::FakeDom dom;
  ASSERT_TRUE(dom.push_history("/").has_value());
  const DomNodeId host = *dom.create_element("main", std::nullopt);
  std::optional<Routes> seen;
  auto root = RenderRoot::create(
      dom,
      component_of([&seen] {
        seen = use_route<Routes>();
        return text_node("view");
      }),
      host);
  ASSERT_TRUE(root.has_value());
  ASSERT_TRUE(seen.has_value());
  EXPECT_EQ(*seen, Routes{Home{}});

  const UrlHistory history{dom};
  ASSERT_TRUE(history.push_route(Routes{User{"7"}}).has_value());
  EXPECT_EQ(*seen, Routes{User{"7"}});

  history.back();
  EXPECT_EQ(*seen, Routes{Home{}});

  history.forward();
  EXPECT_EQ(*seen, Routes{User{"7"}});
}

TEST(RouterHooks, UseNavigatePushesAndRerenders) {
  test::FakeDom dom;
  ASSERT_TRUE(dom.push_history("/").has_value());
  const DomNodeId host = *dom.create_element("main", std::nullopt);
  std::optional<Routes> seen;
  std::optional<RouteHistory<Routes>> navigate;
  auto root = RenderRoot::create(
      dom,
      component_of([&seen, &navigate] {
        seen = use_route<Routes>();
        navigate = use_navigate<Routes>();
        return text_node("view");
      }),
      host);
  ASSERT_TRUE(root.has_value());
  ASSERT_TRUE(seen.has_value());
  EXPECT_EQ(*seen, Routes{Home{}});
  ASSERT_TRUE(navigate.has_value());

  ASSERT_TRUE((*navigate)(Routes{User{"9"}}).has_value());
  const std::expected<std::string, DomError> current_url = dom.current_url();
  ASSERT_TRUE(current_url.has_value());
  EXPECT_EQ(*current_url, "/user/9");
  EXPECT_EQ(*seen, Routes{User{"9"}});
  EXPECT_EQ(dom.location_listener_count(), 1);
}

TEST(RouterHooks, UnsubscribesWhenComponentUnmounts) {
  test::FakeDom dom;
  ASSERT_TRUE(dom.push_history("/").has_value());
  const DomNodeId host = *dom.create_element("main", std::nullopt);
  std::optional<Routes> seen;
  auto root = RenderRoot::create(
      dom,
      component_of([&seen] {
        seen = use_route<Routes>();
        return text_node("view");
      }),
      host);
  ASSERT_TRUE(root.has_value());
  ASSERT_TRUE(seen.has_value());
  EXPECT_EQ(dom.location_listener_count(), 1);
  ASSERT_TRUE(root->remove().has_value());
  EXPECT_EQ(dom.location_listener_count(), 0);
}

TEST(RouterHooks, WithoutDomFallsBackAndNavigateNoOps) {
  const std::string output = render_to_string(component_of([&] {
    const Routes route = use_route<Routes>();
    const RouteHistory<Routes> navigate = use_navigate<Routes>();
    const bool ok = navigate(Routes{User{"9"}}).has_value();
    return text_node(route_label(route) + (ok ? "+ok" : "+err"));
  }));
  EXPECT_NE(output.find("Not found+ok"), std::string::npos);
}

TEST(UrlHistory, PushAndReplaceNotifyAfterSuccess) {
  test::FakeDom dom;
  ASSERT_TRUE(dom.push_history("/").has_value());
  const UrlHistory history{dom};
  int location_changes = 0;
  dom.add_location_listener([&location_changes] { ++location_changes; });

  ASSERT_TRUE(history.push("/user/1").has_value());
  EXPECT_EQ(location_changes, 1);
  ASSERT_TRUE(history.replace("/").has_value());
  EXPECT_EQ(location_changes, 2);
  ASSERT_TRUE(history.push_route(Routes{User{"7"}}).has_value());
  EXPECT_EQ(location_changes, 3);
  ASSERT_TRUE(history.replace_route(Routes{Home{}}).has_value());
  EXPECT_EQ(location_changes, 4);
}

TEST(UrlHistory, ErrorsPropagateWithoutNotifying) {
  test::FakeDom dom;
  ASSERT_TRUE(dom.push_history("/").has_value());
  const UrlHistory history{dom};
  int location_changes = 0;
  dom.add_location_listener([&location_changes] { ++location_changes; });

  dom.fail_next_history_operation(
      DomError{DomErrorKind::HistoryOperationFailed, "push denied"});
  const std::expected<void, DomError> push_result = history.push("/user/7");
  ASSERT_FALSE(push_result.has_value());
  EXPECT_EQ(push_result.error().kind(), DomErrorKind::HistoryOperationFailed);
  EXPECT_EQ(push_result.error().message(), "push denied");
  EXPECT_EQ(history.current_path(), "/");
  EXPECT_EQ(location_changes, 0);

  dom.fail_next_history_operation(
      DomError{DomErrorKind::HistoryOperationFailed, "replace route denied"});
  const std::expected<void, DomError> replace_route_result =
      history.replace_route(Routes{User{"3"}});
  ASSERT_FALSE(replace_route_result.has_value());
  EXPECT_EQ(replace_route_result.error().kind(), DomErrorKind::HistoryOperationFailed);
  EXPECT_EQ(replace_route_result.error().message(), "replace route denied");
  EXPECT_EQ(history.current_path(), "/");
  EXPECT_EQ(location_changes, 0);

  dom.fail_next_history_operation(
      DomError{DomErrorKind::HistoryOperationFailed, "replace denied"});
  const std::expected<void, DomError> replace_result = history.replace("/user/8");
  ASSERT_FALSE(replace_result.has_value());
  EXPECT_EQ(replace_result.error().kind(), DomErrorKind::HistoryOperationFailed);
  EXPECT_EQ(replace_result.error().message(), "replace denied");
  EXPECT_EQ(history.current_path(), "/");
  EXPECT_EQ(location_changes, 0);
}

TEST(UrlHistory, PushReplaceBackAndCurrentPathThroughDom) {
  test::FakeDom dom;
  ASSERT_TRUE(dom.push_history("/").has_value());
  const UrlHistory history{dom};
  EXPECT_EQ(history.current_path(), "/");

  ASSERT_TRUE(history.push_route(Routes{User{"7"}}).has_value());
  EXPECT_EQ(history.current_path(), "/user/7");
  EXPECT_EQ(dom.history_stack().size(), 2);

  ASSERT_TRUE(history.replace_route(Routes{Home{}}).has_value());
  EXPECT_EQ(history.current_path(), "/");
  EXPECT_EQ(dom.history_stack(), (std::vector<std::string>{"/", "/"}));

  ASSERT_TRUE(history.push_route(Routes{Files{"docs"}}).has_value());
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
  ASSERT_TRUE(navigate(Routes{Files{"x/y"}}).has_value());
  EXPECT_EQ(history.current_path(), "/files/x/y");
}

TEST(RouteHistory, NavigationReturnsDomError) {
  test::FakeDom dom;
  ASSERT_TRUE(dom.push_history("/").has_value());
  const UrlHistory history{dom};
  const RouteHistory<Routes> navigate{history};
  int location_changes = 0;
  dom.add_location_listener([&location_changes] { ++location_changes; });

  dom.fail_next_history_operation(
      DomError{DomErrorKind::HistoryOperationFailed, "navigation denied"});
  const std::expected<void, DomError> result = navigate(Routes{User{"2"}});
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().kind(), DomErrorKind::HistoryOperationFailed);
  EXPECT_EQ(result.error().message(), "navigation denied");
  EXPECT_EQ(history.current_path(), "/");
  EXPECT_EQ(location_changes, 0);

  EXPECT_TRUE(RouteHistory<Routes>{}(Routes{Home{}}).has_value());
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
  ASSERT_EQ(element_node->children.size(), 1);
  const auto* link_text = std::get_if<TextNode>(&element_node->children.front());
  ASSERT_NE(link_text, nullptr);
  EXPECT_EQ(link_text->text_content, "Profile");

  ASSERT_EQ(element_node->event_bindings.size(), 1);
  EXPECT_EQ(element_node->event_bindings.front().event_name, "click");
  Event click_event;
  invoke_handler(element_node->event_bindings.front().handler, click_event);
  EXPECT_TRUE(click_event.is_default_prevented())
      << "a plain link click must suppress the browser's own navigation";
  EXPECT_EQ(history.current_path(), "/user/9");
}

TEST(Link, RendersAllChildrenInOrder) {
  test::FakeDom dom;
  ASSERT_TRUE(dom.push_history("/").has_value());
  const UrlHistory history{dom};
  const Node node =
      link(history, Routes{User{"9"}}, {text_node("Profile"), text_node(" 9")});
  const auto* element_node = std::get_if<ElementNode>(&node);
  ASSERT_NE(element_node, nullptr);
  ASSERT_EQ(element_node->children.size(), 2);
  const auto* first_child = std::get_if<TextNode>(&element_node->children[0]);
  ASSERT_NE(first_child, nullptr);
  EXPECT_EQ(first_child->text_content, "Profile");
  const auto* second_child = std::get_if<TextNode>(&element_node->children[1]);
  ASSERT_NE(second_child, nullptr);
  EXPECT_EQ(second_child->text_content, " 9");
}

TEST(Link, RouteHistoryOverloadNavigatesOnClick) {
  test::FakeDom dom;
  ASSERT_TRUE(dom.push_history("/").has_value());
  const UrlHistory history{dom};
  const RouteHistory<Routes> navigate{history};
  const Node node = link(navigate, Routes{Files{"docs"}}, {text_node("Docs")});
  const auto* element_node = std::get_if<ElementNode>(&node);
  ASSERT_NE(element_node, nullptr);
  EXPECT_EQ(element_node->tag_name, "a");
  EXPECT_EQ(attribute_of(*element_node, "href"), "/files/docs");
  ASSERT_EQ(element_node->children.size(), 1);
  const auto* link_text = std::get_if<TextNode>(&element_node->children.front());
  ASSERT_NE(link_text, nullptr);
  EXPECT_EQ(link_text->text_content, "Docs");

  ASSERT_EQ(element_node->event_bindings.size(), 1);
  EXPECT_EQ(element_node->event_bindings.front().event_name, "click");
  Event click_event;
  invoke_handler(element_node->event_bindings.front().handler, click_event);
  EXPECT_TRUE(click_event.is_default_prevented());
  EXPECT_EQ(history.current_path(), "/files/docs");
}
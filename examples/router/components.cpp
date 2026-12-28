// The router example: a small page whose view follows the current
// location. The component reads the route with use_route, gets a
// navigator from use_navigate and builds both links with link.
#include <string>
#include <string_view>
#include <utility>
#include <variant>

#include "graft/builder.hpp"
#include "graft/node.hpp"
#include "graft/router.hpp"

using namespace graft;

namespace {

struct Home {
  bool operator==(const Home&) const = default;
};

struct User {
  std::string id;
  bool operator==(const User&) const = default;
};

struct NotFound {
  bool operator==(const NotFound&) const = default;
};

struct Routes : RouteSet<Routes, Home, User, NotFound> {
  static constexpr std::string_view patterns[] = {"/", "/user/:id", "/not-found"};

  explicit Routes(variant_type value) : RouteSet(std::move(value)) {}

  bool operator==(const Routes&) const = default;

  static Routes from_match(const RouteMatch& match) {
    if (match.pattern == "/user/:id") {
      return Routes{User{decode_url_component(match.parameters.at("id"))}};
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
                          [](const NotFound&) { return std::string{"/not-found"}; },
                      },
                      route.as_variant());
  }
};

std::string route_label(const Routes& route) {
  return std::visit(Overloaded{
                        [](const Home&) -> std::string { return "Home"; },
                        [](const User& user) { return "User " + user.id; },
                        [](const NotFound&) -> std::string { return "Not found"; },
                    },
                    route.as_variant());
}

}  // namespace

Node router_app() {
  const Routes route = use_route<Routes>();
  const RouteHistory<Routes> navigate = use_navigate<Routes>();
  return element("div")
      .child(element("nav")
                 .child(link(navigate, Routes{Home{}}, {text_node("Home")}))
                 .child(link(navigate, Routes{User{"7"}}, {text_node("Profile 7")}))
                 .build())
      .child(element("p").attribute("id", "view").child(text_node(route_label(route))).build())
      .build();
}

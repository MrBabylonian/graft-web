// Directives example entry: mounts the app into the page's <main> and
// portals the toast into its <aside>. The @markup{} block lives in
// components.cpp, which the build transpiles with graft-transpile
// before compiling.
#include <optional>
#include <utility>

#include "components.hpp"
#include "graft/component.hpp"
#include "graft/embind_dom.hpp"
#include "graft/mounted_app.hpp"

using namespace graft;

int main() {
  // The dom and mounted app outlive main(): browser events and
  // animation frames still reach the dom's node registry afterwards.
  static BrowserDom dom;
  static std::optional<MountedApp> handle;

  auto host = dom.find_element_by_id("app");
  if (!host.has_value()) {
    return 1;
  }
  auto overlay = dom.find_element_by_id("overlay");
  if (!overlay.has_value()) {
    return 1;
  }

  prepare_directives_example();

  auto mounted = MountedApp::mount(
      dom,
      component<DirectivesProps>(&directives_app, DirectivesProps{.overlay_host = *overlay}),
      *host);
  if (!mounted.has_value()) {
    return 1;
  }
  handle.emplace(std::move(*mounted));
  return 0;
}

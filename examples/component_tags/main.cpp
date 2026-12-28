// Component tags example entry: mounts the app under <main> in the
// harness page. The @markup{} blocks live in components.cpp, which
// the build transpiles with graft-transpile before compiling.
#include "graft/animation_frame_flush.hpp"
#include "graft/builder.hpp"
#include "graft/component.hpp"
#include "graft/embind_dom.hpp"
#include "graft/node.hpp"
#include "graft/render.hpp"
#include "graft/scheduler.hpp"

using namespace graft;

namespace {

AnimationFrameFlushStrategy animation_frame_strategy;

}  // namespace

// The app: two sibling component tags, each keeping its own count.
// Defined in components.cpp, whose @markup{} blocks graft-transpile
// rewrites into builder calls.
Node component_tags_app();

int main() {
  Scheduler::instance().set_flush_strategy(&animation_frame_strategy);

  // The dom and render root outlive main(): the browser keeps firing
  // events and animation frames after main returns, and every one of
  // those callbacks reaches into the dom's node registry.
  static BrowserDom dom;

  auto host = dom.create_element("main", std::nullopt);
  if (!host.has_value()) {
    return 1;
  }
  auto body = dom.body_id();
  if (!body.has_value()) {
    return 1;
  }
  if (!dom.append_child(*body, *host).has_value()) {
    return 1;
  }

  static auto render_root = RenderRoot::create(
      dom,
      component_of(&component_tags_app), *host);
  if (!render_root.has_value()) {
    return 1;
  }
  return 0;
}

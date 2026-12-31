// Fetch example entry: creates and mounts its own <main> host, as the
// counter and router examples do. BrowserDom construction installs the
// browser fetch source; no page markup or page script helper is needed.
#include <optional>

#include "graft/animation_frame_flush.hpp"
#include "graft/component.hpp"
#include "graft/embind_dom.hpp"
#include "graft/node.hpp"
#include "graft/render.hpp"
#include "graft/scheduler.hpp"

using namespace graft;

namespace {

AnimationFrameFlushStrategy animation_frame_strategy;

}  // namespace

Node fetch_app();

int main() {
  Scheduler::instance().set_flush_strategy(&animation_frame_strategy);

  // The dom and render root outlive main(): the browser keeps firing
  // events and animation frames after main returns.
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
      component_of(&fetch_app), *host);
  if (!render_root.has_value()) {
    return 1;
  }
  return 0;
}

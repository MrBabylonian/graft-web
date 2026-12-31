// Passive listeners example: the page holds <main id="app"> and
// <aside id="nonpassive-host">. A passive wheel zone sits under the
// app root; a non-passive wheel zone is portaled to the separate
// host, so each zone has its own capture root and listener mode.
// dispatchEvent tells whether the default was canceled.
#include <optional>
#include <string>
#include <utility>

#include "graft/animation_frame_flush.hpp"
#include "graft/builder.hpp"
#include "graft/component.hpp"
#include "graft/embind_dom.hpp"
#include "graft/hooks.hpp"
#include "graft/mounted_app.hpp"
#include "graft/scheduler.hpp"
#include "graft/state.hpp"

using namespace graft;

namespace {

AnimationFrameFlushStrategy animation_frame_strategy;

}  // namespace

int main() {
  Scheduler::instance().set_flush_strategy(&animation_frame_strategy);

  static BrowserDom dom;
  static std::optional<MountedApp> mounted_app;

  auto host = dom.find_element_by_id("app");
  auto nonpassive_host = dom.find_element_by_id("nonpassive-host");
  if (!host.has_value() || !nonpassive_host.has_value()) {
    return 1;
  }

  const DomNodeId portal_target = *nonpassive_host;
  const auto app_body = [portal_target] {
    const State<int> passive_count = use_state<int>(0);
    const State<int> nonpassive_count = use_state<int>(0);
    return element("div")
        .attribute("id", "passive-root")
        .child(element("div")
                   .attribute("id", "passive-zone")
                   .event("wheel",
                          [passive_count](Event& event) {
                            event.prevent_default();
                            passive_count.set(passive_count.get() + 1);
                          },
                          true)
                   .build())
        .child(element("p")
                   .attribute("id", "passive-count")
                   .child(text_node(std::to_string(passive_count.get())))
                   .build())
        .child(portal(element("div")
                          .attribute("id", "nonpassive-zone")
                          .event("wheel",
                                 [nonpassive_count](Event& event) {
                                   event.prevent_default();
                                   nonpassive_count.set(nonpassive_count.get() + 1);
                                 },
                                 false)
                          .child(element("p")
                                     .attribute("id", "nonpassive-count")
                                     .child(text_node(std::to_string(nonpassive_count.get())))
                                     .build())
                          .build(),
                      portal_target))
        .build();
  };

  auto mounted = MountedApp::mount(dom, component_of(app_body), *host);
  if (!mounted.has_value()) {
    return 1;
  }
  mounted_app.emplace(std::move(*mounted));
  return 0;
}

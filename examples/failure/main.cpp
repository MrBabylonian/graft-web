// Failures in the browser: a C++ exception from a handler or a render
// reaches the failure reporter, which leaves the message on window, and a
// JavaScript error reaches the page with its own message.
#include <emscripten/val.h>

#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

#include "graft/animation_frame_flush.hpp"
#include "graft/mounted_app.hpp"
#include "graft/builder.hpp"
#include "graft/component.hpp"
#include "graft/embind_dom.hpp"
#include "graft/failure_reporter.hpp"
#include "graft/scheduler.hpp"
#include "graft/state.hpp"

using namespace graft;
using emscripten::val;

namespace {

AnimationFrameFlushStrategy animation_frame_strategy;

Node failing_app() {
  const State<bool> is_broken = use_state<bool>(false);
  const State<bool> has_bad_tag = use_state<bool>(false);
  if (is_broken.get()) {
    throw std::runtime_error{"the render failed"};
  }
  if (has_bad_tag.get()) {
    return element("not a tag name").build();
  }
  return element("div")
      .child(element("button")
                 .attribute("id", "handler")
                 .event("click", [] { throw std::runtime_error{"the handler failed"}; })
                 .child(text_node("throw in a handler"))
                 .build())
      .child(element("button")
                 .attribute("id", "render")
                 .event("click", [is_broken] { is_broken.set(true); })
                 .child(text_node("throw in a render"))
                 .build())
      .child(element("button")
                 .attribute("id", "script-in-handler")
                 .event("click",
                        [] {
                          val::global("JSON").call<val>("parse", std::string{"nope"});
                        })
                 .child(text_node("fail in JavaScript from a handler"))
                 .build())
      .child(element("button")
                 .attribute("id", "script-in-render")
                 .event("click", [has_bad_tag] { has_bad_tag.set(true); })
                 .child(text_node("fail in JavaScript from a render"))
                 .build())
      .build();
}

}  // namespace

int main() {
  set_failure_callback(
      [](const Failure& failure) { val::global().set("_failure", failure.message); });
  Scheduler::instance().set_flush_strategy(&animation_frame_strategy);

  // Both outlive main(): the browser keeps delivering events and
  // frames, and each reaches into the dom's registry and the app.
  static BrowserDom dom;
  static std::optional<MountedApp> app;

  auto host = dom.find_element_by_id("app");
  if (!host.has_value()) {
    return 1;
  }
  auto mounted = MountedApp::mount(dom, component_of(&failing_app), *host);
  if (!mounted.has_value()) {
    return 1;
  }
  app.emplace(std::move(*mounted));
  return 0;
}

// Hydration example entry: the page holds <main id="app">. This
// program renders the app to a string, lets the browser's own HTML
// parser turn it into DOM, then hydrates that DOM instead of
// rebuilding it. window.__scenario picks the markup: "match" (the
// default) hydrates the same tree, "mismatch" serves different
// markup so hydration fails and the app falls back to a fresh mount.
// The outcome is published on window.__hydration for the spec.
#include <emscripten/val.h>

#include <string>

#include "graft/animation_frame_flush.hpp"
#include "graft/mounted_app.hpp"
#include "graft/builder.hpp"
#include "graft/component.hpp"
#include "graft/embind_dom.hpp"
#include "graft/server_renderer.hpp"
#include "graft/state.hpp"

using namespace graft;
using emscripten::val;

namespace {

AnimationFrameFlushStrategy animation_frame_strategy;

Node counter_view() {
  State<int> count = use_state<int>(0);
  return element("div")
      .attribute("id", "root")
      .child(element("p").child(text_node("Count: ")).child(text_node(std::to_string(count.get()))).build())
      .child(element("button")
                 .attribute("type", "button")
                 .event("click", [count] { count.set(count.get() + 1); })
                 .child(text_node("Increment"))
                 .build())
      .build();
}

Node counter_app() { return component_of(&counter_view); }

// What a server with different data would have sent.
Node other_server_app() {
  return element("section").attribute("id", "root").child(text_node("from elsewhere")).build();
}

}  // namespace

int main() {
  Scheduler::instance().set_flush_strategy(&animation_frame_strategy);

  // Both outlive main(): the browser keeps delivering events and
  // frames, and each reaches into the dom's registry and the app.
  static BrowserDom dom;
  static std::optional<MountedApp> app;

  auto host = dom.find_element_by_id("app");
  if (!host.has_value()) {
    return 1;
  }

  val scenario_value = val::global()["__scenario"];
  const bool mismatch = scenario_value.isString() && scenario_value.as<std::string>() == "mismatch";
  const std::string markup = render_to_string(mismatch ? other_server_app() : counter_app());
  val host_val = dom.node_val(*host);
  host_val.set("innerHTML", markup);

  // The nodes the browser parsed, kept to prove hydration adopts them.
  val before = val::object();
  before.set("button", host_val.call<val>("querySelector", std::string{"button"}));
  before.set("paragraph", host_val.call<val>("querySelector", std::string{"p"}));
  val::global().set("__before", before);

  val outcome = val::object();
  auto hydrated = MountedApp::hydrate(dom, counter_app(), *host);
  if (hydrated.has_value()) {
    app.emplace(std::move(*hydrated));
    outcome.set("status", std::string{"hydrated"});
  } else {
    outcome.set("status", std::string{"fell-back"});
    outcome.set("error", hydrated.error().message());
    auto mounted = MountedApp::mount(dom, counter_app(), *host);
    if (!mounted.has_value()) {
      return 1;
    }
    app.emplace(std::move(*mounted));
  }
  val::global().set("__hydration", outcome);
  return 0;
}

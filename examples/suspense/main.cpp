// Suspense example entry: the page holds <main id="app">. The app is a
// button, a Suspense boundary around a component that waits on a
// pending work, and a closing paragraph. Clicking the button finishes
// the pending work. window.__scenario picks how the app starts:
// "hydrate" (the default) serves server-rendered markup with the
// fallback showing and hydrates it, "mount" mounts into an empty
// host. window.__before holds the fallback element the browser
// parsed, to prove hydration adopted it.
#include <emscripten/val.h>

#include <memory>
#include <optional>
#include <string>

#include "graft/animation_frame_flush.hpp"
#include "graft/mounted_app.hpp"
#include "graft/builder.hpp"
#include "graft/component.hpp"
#include "graft/embind_dom.hpp"
#include "graft/server_renderer.hpp"
#include "graft/suspense.hpp"

using namespace graft;
using emscripten::val;

namespace {

AnimationFrameFlushStrategy animation_frame_strategy;

// What the client waits on: the button completes it.
std::optional<PendingWork> client_pending_work;

// What the server waited on: never completed, so its markup holds the
// fallback.
std::optional<PendingWork> server_pending_work;

Node client_content() {
  if (!client_pending_work->is_complete()) {
    return suspend(*client_pending_work);
  }
  return element("p").attribute("id", "content").child(text_node("Loaded")).build();
}

Node server_content() {
  return suspend(*server_pending_work);
}

Node app(Node (*content)()) {
  return element("div")
      .attribute("id", "root")
      .child(element("button")
                 .attribute("type", "button")
                 .attribute("id", "finish")
                 .event("click",
                        [] {
                          if (client_pending_work.has_value()) {
                            client_pending_work->complete();
                          }
                        })
                 .child(text_node("Finish"))
                 .build())
      .child(suspense(element("p").attribute("id", "fallback").child(text_node("Loading")).build(),
                      {component_of(content)}))
      .child(element("p").attribute("id", "tail").child(text_node("Done")).build())
      .build();
}

}  // namespace

int main() {
  Scheduler::instance().set_flush_strategy(&animation_frame_strategy);

  static BrowserDom dom;
  static std::optional<MountedApp> handle;

  client_pending_work.emplace();
  server_pending_work.emplace();

  auto host = dom.find_element_by_id("app");
  if (!host.has_value()) {
    return 1;
  }

  val scenario_value = val::global()["__scenario"];
  const bool mount_only = scenario_value.isString() && scenario_value.as<std::string>() == "mount";
  val outcome = val::object();
  if (mount_only) {
    auto mounted = MountedApp::mount(dom, app(client_content), *host);
    if (!mounted.has_value()) {
      return 1;
    }
    handle.emplace(std::move(*mounted));
    outcome.set("status", std::string{"mounted"});
  } else {
    val host_val = dom.node_val(*host);
    host_val.set("innerHTML", render_to_string(app(server_content)));
    val before = val::object();
    before.set("fallback", host_val.call<val>("querySelector", std::string{"#fallback"}));
    val::global().set("__before", before);

    auto hydrated = MountedApp::hydrate(dom, app(client_content), *host);
    if (!hydrated.has_value()) {
      outcome.set("status", std::string{"failed"});
      outcome.set("error", hydrated.error().message());
      val::global().set("__suspense", outcome);
      return 0;
    }
    handle.emplace(std::move(*hydrated));
    outcome.set("status", std::string{"hydrated"});
  }
  val::global().set("__suspense", outcome);
  return 0;
}

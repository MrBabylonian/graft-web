// The async example: one Suspense boundary around a use_task fetch.
// Changing the mode changes the dependency, so the previous task is
// cancelled and a fresh fetch starts. Builder calls only; the
// transpiler passes this source through unchanged.
#include <string>
#include <utility>

#include "graft/builder.hpp"
#include "graft/fetch.hpp"
#include "graft/hooks.hpp"
#include "graft/node.hpp"
#include "graft/state.hpp"
#include "graft/task.hpp"

using namespace graft;

namespace {

Task<std::string> fetch_body(std::string url) {
  auto response = co_await graft::fetch(std::move(url));
  co_return response.body;
}

}  // namespace

Node async_app() {
  State<std::string> mode = use_state<std::string>(std::string{"ok"});
  const std::string url =
      mode.get() == "missing" ? "/e2e/fetch_missing.json" : "/e2e/fetch_fixture.json";

  return element("div")
      .attribute("id", "async-root")
      .child(element("button")
                 .attribute("id", "load-ok")
                 .attribute("type", "button")
                 .event("click", [mode] { mode.set(std::string{"ok"}); })
                 .child(text_node("load ok"))
                 .build())
      .child(element("button")
                 .attribute("id", "load-missing")
                 .attribute("type", "button")
                 .event("click", [mode] { mode.set(std::string{"missing"}); })
                 .child(text_node("load missing"))
                 .build())
      .child(suspense(
          element("p").attribute("id", "async-fallback").child(text_node("Loading")).build(),
          {component_of([url] {
             const AsyncSnapshot<std::string> snapshot =
                 use_task([url] { return fetch_body(url); }, DependencyList(url));
             if (snapshot.is_pending()) {
               return text_node("pending");
             }
             if (snapshot.error.has_value()) {
               return element("p")
                   .attribute("id", "async-error")
                   .child(text_node(snapshot.error.value()))
                   .build();
             }
             return element("p")
                 .attribute("id", "async-result")
                 .child(text_node(snapshot.value.value_or("<unset>")))
                 .build();
           })}))
      .build();
}

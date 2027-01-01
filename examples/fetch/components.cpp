// The fetch example: an effect starts a fetch task and cancels it when
// the request changes. The @markup{} block below is rewritten into
// graft builder calls by graft-transpile before this file is compiled.
#include <memory>
#include <string>
#include <utility>

#include "components.hpp"

#include "graft/builder.hpp"
#include "graft/fetch.hpp"
#include "graft/hooks.hpp"
#include "graft/node.hpp"
#include "graft/state.hpp"
#include "graft/task.hpp"

using namespace graft;

namespace {

Task<FetchResponse> load_fixture(std::string url) {
  co_return co_await graft::fetch(std::move(url));
}

struct EffectState {
  std::shared_ptr<Task<FetchResponse>> task;
};

}  // namespace

Node fetch_app() {
  State<std::string> output = use_state<std::string>("loading");
  State<int> request_id = use_state<int>(0);
  Ref<EffectState> holder = use_ref<EffectState>([] { return EffectState{}; });

  const auto select_request = [request_id, output](int id) {
    request_id.set(id);
    output.set("loading");
  };

  use_effect(
      [holder, output, request_id]() -> EffectBody {
        // Factory only: capture this render's values. No Task is
        // created or started here.
        const int id = request_id.get();
        const std::string url = id == 0 ? "/e2e/fetch_fixture.json"
                             : id == 1 ? "/e2e/fetch_fixture_slow.json"
                                       : "/e2e/fetch_missing.json";
        return EffectBody{
            .run = [holder, output, url]() {
              auto task = std::make_shared<Task<FetchResponse>>(load_fixture(url));
              holder->task = task;
              std::weak_ptr<Task<FetchResponse>> weak = task;
              task->start([weak, output] {
                if (auto locked = weak.lock()) {
                  try {
                    output.set(locked->take_result().body);
                  } catch (const graft::FetchError& fetch_error) {
                    output.set("error: " + fetch_error.message());
                  }
                }
              });
            },
            .cleanup = [holder]() {
              if (holder->task) {
                holder->task->cancel();
                holder->task.reset();
              }
            },
        };
      },
      DependencyList{request_id.get()});

  return @markup{
    <div id="fetch-root">
      <p id="fetch-output">{graft::text_node(output.get())}</p>
      <button id="load-ok" type="button" on:click={[select_request] {
        select_request(0);
      }}>load ok</button>
      <button id="load-slow" type="button" on:click={[select_request] {
        select_request(1);
      }}>load slow</button>
      <button id="load-missing" type="button" on:click={[select_request] {
        select_request(2);
      }}>load missing</button>
    </div>
  };
}

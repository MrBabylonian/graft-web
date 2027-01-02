// The workers example: a Fibonacci request runs in a real worker
// module while the page keeps handling its own ticks. The @markup{}
// block below is rewritten into graft builder calls by graft-transpile
// before this file is compiled.
#include "components.hpp"

#include <map>
#include <memory>
#include <string>
#include <typeindex>
#include <variant>

#include "fib_service.hpp"
#include "graft/builder.hpp"
#include "graft/hooks.hpp"
#include "graft/node.hpp"
#include "graft/state.hpp"
#include "graft/worker_browser.hpp"

using namespace graft;

Node workers_app() {
  State<std::string> result = use_state<std::string>(std::string("waiting"));
  State<int> heartbeat = use_state<int>(0);

  static const std::shared_ptr<BrowserWorkerTransport> transport =
      std::make_shared<BrowserWorkerTransport>(std::map<std::type_index, std::string>{
          {std::type_index(typeid(FibonacciService)), "/build/wasm/fib_worker.mjs"}});

  WorkerClient<FibonacciService>::Handle handle =
      use_worker<FibonacciService, FibRequest, FibResult>(
          transport, [result](FibonacciService::Message message) {
            if (const auto* fib_result = std::get_if<FibResult>(&message)) {
              result.set("fib(44) = " + std::to_string(fib_result->value));
            }
          });

  return @markup{
    <div class="workers">
      <p id="result">{graft::text_node(result.get())}</p>
      <button id="compute" type="button" on:click={[handle] { handle.send(FibRequest{44}); }}>compute</button>
      <p id="heartbeat">{graft::text_node(std::to_string(heartbeat.get()))}</p>
      <button id="tick" type="button" on:click={[heartbeat] { heartbeat.set(heartbeat.get() + 1); }}>tick</button>
    </div>
  };
}

// The Counter component: one count, one button. The @markup{} block
// below is rewritten into graft builder calls by graft-transpile
// before this file is compiled.
#include "graft/builder.hpp"
#include "graft/node.hpp"
#include "graft/state.hpp"

using namespace graft;

// The link's click handler calls prevent_default, which the reconciler
// records and the browser dom applies to the real DOM event. The
// e2e test asserts the click does not navigate.
Node counter_component() {
  State<int> count = use_state<int>(0);
  int current_count = count.get();
  Node count_text = graft::text_node("Count: " + std::to_string(current_count));
  return @markup{
    <div>
      <p>{count_text}</p>
      <button type="button" on:click={[count] { count.set(count.get() + 1); }}>Increment</button>
      <a href="https://example.com/should-not-navigate" on:click={[](Event& event) { event.prevent_default(); }}>link</a>
    </div>
  };
}

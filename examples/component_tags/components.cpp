// The CounterTag component and the app that mounts two of them. The
// @markup{} blocks below are rewritten into graft builder calls by
// graft-transpile before this file is compiled.
#include <string>

#include "graft/builder.hpp"
#include "graft/node.hpp"
#include "graft/state.hpp"

using namespace graft;

struct CounterTagProps {
  int start{0};
  std::string label;
};

Node CounterTag(CounterTagProps props) {
  State<int> count = use_state<int>(props.start);
  return @markup{
    <div class="counter">
      <span class="label">{graft::text_node(props.label)}</span>
      <span class="count">{graft::text_node(std::to_string(count.get()))}</span>
      <button type="button" on:click={[count] { count.set(count.get() + 1); }}>+</button>
    </div>
  };
}

Node component_tags_app() {
  return @markup{
    <div class="component-tags">
      <CounterTag key={"first"} start={0} label="first" />
      <CounterTag key={"second"} start={10} label="second" />
    </div>
  };
}

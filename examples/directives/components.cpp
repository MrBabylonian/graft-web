// The directives example: one @markup block that uses every approved
// directive form. The block below is rewritten into graft builder
// calls by graft-transpile before this file is compiled.
#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "components.hpp"
#include "graft/builder.hpp"
#include "graft/component.hpp"
#include "graft/element_ref.hpp"
#include "graft/node.hpp"
#include "graft/pending_work.hpp"
#include "graft/state.hpp"
#include "graft/suspense.hpp"

using namespace graft;

namespace {

std::optional<PendingWork> lazy_pending_work;

Node lazy_content() {
  // prepare_directives_example() runs before mount; without it there is
  // no pending work to wait on, so render the ready content.
  if (lazy_pending_work.has_value() && !lazy_pending_work->is_complete()) {
    return suspend(*lazy_pending_work);
  }
  return @markup{<p id="lazy-content">Ready</p>};
}

}  // namespace

void prepare_directives_example() {
  if (!lazy_pending_work.has_value()) {
    lazy_pending_work.emplace();
  }
}

Node directives_app(DirectivesProps props) {
  State<bool> show_alternate = use_state<bool>(false);
  State<std::vector<std::string>> items =
      use_state<std::vector<std::string>>(std::vector<std::string>{"alpha", "beta"});
  State<ElementRef> ref_handle = use_state<ElementRef>(ElementRef{});
  State<std::string> ref_status = use_state<std::string>(std::string{});

  return @markup{
    <div id="directives-root">
      <button id="toggle" type="button" on:click={[show_alternate] {
        show_alternate.set(!show_alternate.get());
      }}>toggle</button>
      @if (show_alternate.get()) { <p id="branch">on</p> } @else { <p id="branch">off</p> }
      <ul id="items">
        @for (const auto& entry : items.get()) {
          <li key={entry}>{graft::text_node(entry)}</li>
        }
      </ul>
      <button id="reverse" type="button" on:click={[items] {
        std::vector<std::string> reversed = items.get();
        std::reverse(reversed.begin(), reversed.end());
        items.set(std::move(reversed));
      }}>reverse</button>
      @fragment {
        <span id="frag-a">a</span><span id="frag-b">b</span>
      }
      <input id="ref-input" element_ref={ref_handle.get()} />
      <button id="check-ref" type="button" on:click={[ref_handle, ref_status] {
        ref_status.set(ref_handle.get().get().has_value() ? "ref set" : "ref unset");
      }}>check ref</button>
      <p id="ref-status">{graft::text_node(ref_status.get())}</p>
      @suspense (fallback = element("p").attribute("id", "fallback").child(text_node("Loading")).build()) {
        {component_of(lazy_content)}
      }
      <button id="finish" type="button" on:click={[] {
        if (lazy_pending_work.has_value()) {
          lazy_pending_work->complete();
        }
      }}>finish</button>
      @portal (target = props.overlay_host) { <p id="toast">Toast</p> }
    </div>
  };
}

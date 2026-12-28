// The event data example: handlers format the keyboard, mouse and
// form fields the browser dom delivers through Event. The @markup{}
// block below is rewritten into graft builder calls by graft-transpile
// before this file is compiled.
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "graft/builder.hpp"
#include "graft/event.hpp"
#include "graft/node.hpp"
#include "graft/state.hpp"

using namespace graft;

namespace {

std::string format_text_or_dash(const std::optional<std::string>& text) {
  return text.value_or("-");
}

std::string format_flag(bool enabled) { return enabled ? "1" : "0"; }

std::string format_integer_or_dash(const std::optional<int>& number) {
  if (!number.has_value()) {
    return "-";
  }
  return std::to_string(*number);
}

std::string format_unsigned_or_dash(const std::optional<std::uint32_t>& number) {
  if (!number.has_value()) {
    return "-";
  }
  return std::to_string(*number);
}

std::string format_coordinate_or_dash(const std::optional<double>& coordinate) {
  if (!coordinate.has_value()) {
    return "-";
  }
  return std::to_string(*coordinate);
}

std::string join_file_names(const std::vector<std::string>& file_names) {
  std::string joined;
  for (std::size_t index = 0; index < file_names.size(); ++index) {
    if (index != 0) {
      joined += ",";
    }
    joined += file_names[index];
  }
  return joined;
}

std::string format_key_result(const Event& event) {
  return "key=" + format_text_or_dash(event.key()) +
         ";code=" + format_text_or_dash(event.code()) +
         ";repeat=" + format_flag(event.is_repeat()) +
         ";shift=" + format_flag(event.is_shift_pressed()) +
         ";ctrl=" + format_flag(event.is_ctrl_pressed()) +
         ";alt=" + format_flag(event.is_alt_pressed()) +
         ";meta=" + format_flag(event.is_meta_pressed());
}

std::string format_click_result(const Event& event) {
  return "button=" + format_integer_or_dash(event.button()) +
         ";buttons=" + format_unsigned_or_dash(event.buttons()) +
         ";client_x=" + format_coordinate_or_dash(event.client_x()) +
         ";client_y=" + format_coordinate_or_dash(event.client_y()) +
         ";page_x=" + format_coordinate_or_dash(event.page_x()) +
         ";page_y=" + format_coordinate_or_dash(event.page_y());
}

std::string format_check_result(const Event& event) {
  return event.checked() == true ? "checked=1" : "checked=0";
}

std::string format_select_result(const Event& event) {
  return "selected_index=" + format_integer_or_dash(event.selected_index()) +
         ";value=" + format_text_or_dash(event.target_value());
}

std::string format_files_result(const Event& event) {
  return "files=" + join_file_names(event.files());
}

}  // namespace

Node event_data_app() {
  State<std::string> key_result = use_state<std::string>(std::string{});
  State<std::string> click_result = use_state<std::string>(std::string{});
  State<std::string> check_result = use_state<std::string>(std::string{});
  State<std::string> select_result = use_state<std::string>(std::string{});
  State<std::string> files_result = use_state<std::string>(std::string{});

  return @markup{
    <div class="event-data">
      <input id="key-input" type="text" on:keydown={[key_result](Event& event) {
        key_result.set(format_key_result(event));
      }} />
      <p id="key-result">{graft::text_node(key_result.get())}</p>
      <button id="click-target" type="button" on:click={[click_result](Event& event) {
        click_result.set(format_click_result(event));
      }}>click</button>
      <p id="click-result">{graft::text_node(click_result.get())}</p>
      <input id="check-target" type="checkbox" on:change={[check_result](Event& event) {
        check_result.set(format_check_result(event));
      }} />
      <p id="check-result">{graft::text_node(check_result.get())}</p>
      <select id="select-target" on:change={[select_result](Event& event) {
        select_result.set(format_select_result(event));
      }}>
        <option value="alpha">alpha</option>
        <option value="beta">beta</option>
      </select>
      <p id="select-result">{graft::text_node(select_result.get())}</p>
      <input id="file-target" type="file" multiple on:change={[files_result](Event& event) {
        files_result.set(format_files_result(event));
      }} />
      <p id="files-result">{graft::text_node(files_result.get())}</p>
    </div>
  };
}

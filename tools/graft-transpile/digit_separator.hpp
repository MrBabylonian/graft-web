#pragma once

#include <cstddef>
#include <string_view>

namespace graft::transpile {

inline bool is_hex_digit(char character) {
  return (character >= '0' && character <= '9') || (character >= 'a' && character <= 'f') ||
         (character >= 'A' && character <= 'F');
}

// A ' between two digits is a C++ digit separator, not a character
// literal opener. Decimal separators need no prefix check; hex
// separators need a 0x / 0X prefix on the digit run, scanning back
// over hex digits and earlier separators.
inline bool is_digit_separator(std::string_view text, std::size_t index) {
  if (text[index] != '\'' || index == 0 || index + 1 >= text.size() ||
      !is_hex_digit(text[index - 1]) || !is_hex_digit(text[index + 1])) {
    return false;
  }
  if (text[index - 1] >= '0' && text[index - 1] <= '9' && text[index + 1] >= '0' &&
      text[index + 1] <= '9') {
    return true;
  }
  std::size_t run_start = index;
  while (run_start > 0 && (is_hex_digit(text[run_start - 1]) || text[run_start - 1] == '\'')) {
    --run_start;
  }
  return run_start >= 2 && text[run_start - 2] == '0' &&
         (text[run_start - 1] == 'x' || text[run_start - 1] == 'X');
}

}  // namespace graft::transpile

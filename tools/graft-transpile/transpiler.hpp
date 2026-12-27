#pragma once

#include <expected>
#include <string>
#include <string_view>

#include "graft/error.hpp"

namespace graft::transpile {

class Transpiler {
 public:
  std::expected<std::string, TranspileError> transpile(std::string_view source) const;
};

}  // namespace graft::transpile

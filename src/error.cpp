#include "graft/error.hpp"

namespace graft {

const char* DomError::what() const noexcept { return message_.c_str(); }

const char* TranspileError::what() const noexcept { return message_.c_str(); }

}  // namespace graft

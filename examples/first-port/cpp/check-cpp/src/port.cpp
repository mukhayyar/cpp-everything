#include "port.h"

namespace port {

ce::Result<bool> has_at(std::string_view text) {
  return text.find('@') != std::string_view::npos;
}

}  // namespace port

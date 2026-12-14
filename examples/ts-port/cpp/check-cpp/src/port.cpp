// Port of check.ts.
#include "port.h"

namespace port {

ce::Result<bool> hasAt(std::string_view text) {
  return text.find('@') != std::string_view::npos;
}

ce::Result<double> mean(std::span<const double> values) {
  if (values.empty()) return ce::err("RangeError", "empty");
  double total = 0;
  for (const double v : values) total += v;
  return total / static_cast<double>(values.size());
}

}  // namespace port

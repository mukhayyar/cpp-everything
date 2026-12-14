// codegen.hpp - the files `bridge` writes into a port crate.
#pragma once

#include "spec.hpp"

namespace ce {

// Writes everything but src/port.cpp, which is only created when missing.
// Returns true when src/port.cpp was created.
bool write_crate(const Crate& crate);

}  // namespace ce

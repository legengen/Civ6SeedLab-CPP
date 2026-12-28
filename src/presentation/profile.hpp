#pragma once
#include "diagnostics/profile.hpp"
#include <iosfwd>
#include <span>

namespace seedlab::cli {
void print_profile(std::ostream &, std::span<const diagnostics::Profile>, std::uint64_t maps);
} // 命名空间 seedlab::cli

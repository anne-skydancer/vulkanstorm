// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// The fixed-size value types the proxy geometry uses.
#include <array>
#include <cstdint>

namespace llproxymesh
{
using Word = std::uint32_t;
using Real3 = std::array<float, 3>;
using Real4 = std::array<float, 4>;
} // namespace llproxymesh

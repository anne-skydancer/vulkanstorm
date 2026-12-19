// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <string>

class LLWindow;
namespace render_extract::m5
{
// Display thread only. Selection precedes the creation of the WGL context
// and shader selection. Other executables retain the platform default.
void select(const std::string& executable) noexcept;
bool selected() noexcept;
void open();
bool active() noexcept;
std::uint64_t display() noexcept;
bool begin(int width, int height);
bool needsGeometry() noexcept;
void submitWorld();
void present(LLWindow& window);
void close();
}

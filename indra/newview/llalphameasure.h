// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstdint>

namespace llmeasure
{
// The main pipeline owns this pass on the display context. The three
// attachments and the four input names belong to the caller for one draw.
class Pass final
{
    std::uint32_t mProgram{}, mArray{};
    bool mAttempted{};

public:
    Pass() = default;
    Pass(const Pass&) = delete;
    Pass& operator=(const Pass&) = delete;
    void prepare();
    void release() noexcept;
    bool draw(const std::array<std::uint32_t, 4>& inputs) const noexcept;
};
}

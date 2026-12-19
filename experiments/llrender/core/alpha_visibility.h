// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace render::stochastic
{
// Proof supplied by texture residency, never a guess from the base tint,
// a thumbnail or one mip. A changed image, sampler or animation invalidates
// the proof. Only the three ordinary stochastic passes may omit the draw.
struct Visibility
{
    std::uint64_t bindingEpoch{}, clearEpoch{};
    bool clearAtAllSamples{}, ordinaryBlend{}, possibleGlare{}, otherOutputs{};
    bool omit() const noexcept
    {
        return bindingEpoch && bindingEpoch==clearEpoch && clearAtAllSamples &&
               ordinaryBlend && !possibleGlare && !otherOutputs;
    }
};
}

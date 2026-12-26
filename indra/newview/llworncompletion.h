// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
/**
 * @file llworncompletion.h
 * @brief Has the simulator send what the people around wear and did not get (the rules: llworncomplete.h).
 */
#pragma once

#include "llworncomplete.h"
#include "llsingleton.h"
#include "lluuid.h"

class LLVOAvatar;

// Main thread only.
class LLWornCompletion : public LLSingleton<LLWornCompletion>
{
    LLSINGLETON_EMPTY_CTOR(LLWornCompletion);

public:
    // every frame; looks once a second
    void update();

    // someone was reset by hand: their region is asked again, whatever is known to be missing
    void reload(const LLVOAvatar& avatar);

    // a region was asked less than llworncomplete::RUSH ago
    bool isRush() const;

private:
    void stop();
    void tellRegions();

    llworncomplete::Completion<LLUUID> mCompletion;
    std::vector<std::uint64_t> mRegions; // told to send everything
    double mLooked = 0.0;
    double mRushSince = -llworncomplete::RUSH;
    bool mRunning = false;
};

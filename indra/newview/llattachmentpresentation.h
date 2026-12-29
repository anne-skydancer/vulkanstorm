// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <chrono>
#include <iosfwd>

class LLVOAvatar;

namespace LLAttachmentPresentation
{
// Viewer-thread diagnostic. No retained references to the avatar or its GL resources.
void start(std::chrono::steady_clock::time_point epoch);
void stop();
void arrive(LLVOAvatar& avatar);
void forget(LLVOAvatar& avatar);
void append(std::ostream& out, LLVOAvatar& avatar);
unsigned firstRigMs(const LLVOAvatar& avatar);

// Explicit scopes exclude auxiliary cameras, HUDs, shadow maps and snapshots.
// The only offscreen work measured is the generation of a wearer's impostor.
class ViewScope
{
public:
    explicit ViewScope(bool eligible, const LLVOAvatar* image_owner = nullptr);
    ~ViewScope();
    ViewScope(const ViewScope&) = delete;
    ViewScope& operator=(const ViewScope&) = delete;

private:
    bool mPrevious;
    bool mPreviousRig;
    const LLVOAvatar* mPreviousOwner;
};

enum class Skip : unsigned { None, Palette, Buffer, IncompleteImage };
void skipped(const LLVOAvatar* avatar, Skip why);
void imageReady(const LLVOAvatar* avatar);
void billboard(const LLVOAvatar* avatar, unsigned vertices);

// No lookup outside a sampled view or for a static batch. Worker GL contexts
// never enter the viewer's sampling scope.
inline thread_local bool sampling = false;
void submitted(const LLVOAvatar* avatar);
inline void rigged(const LLVOAvatar* avatar, unsigned indices)
{
    if (sampling && avatar && indices >= 3) submitted(avatar);
}
}

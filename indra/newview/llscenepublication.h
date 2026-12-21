// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

namespace llscene
{
// One display thread owns the scene. The caller must pass the original
// snapshot intent, before deferred rendering changes the pass selection.
class Publication final
{
public:
    class View final
    {
    public:
        View(Publication& scene, bool auxiliary) noexcept
            : mScene(scene), mCanPrepare(++scene.mDepth == 1 && !auxiliary)
        {
        }
        ~View() { --mScene.mDepth; }
        View(const View&) = delete;
        View& operator=(const View&) = delete;

        // A callback may open another display (including from a texture
        // callback). Consume permission before entering any viewer code.
        template<class Prepare>
        void prepare(Prepare&& producer)
        {
            if (!mCanPrepare || mScene.mDepth != 1) return;
            mCanPrepare = false;
            producer();
            ++mScene.mRevision;
        }

    private:
        Publication& mScene;
        bool mCanPrepare;
    };

    std::uint64_t revision() const noexcept { return mRevision; }
    bool active() const noexcept { return mDepth != 0; }
    bool nested() const noexcept { return mDepth > 1; }

private:
    std::size_t mDepth = 0;
    std::uint64_t mRevision = 0;
};

// A view can discover a new object (off-camera caster, HUD, particle
// group). Finish only the buffers it dirtied. Leave pre-existing work
// for the display owner. Keep a strong reference across each callback
// because it can append work and reallocate the backing vector.
template<class Groups>
void finishMeshes(Groups& groups, std::size_t first)
{
    for (auto index = first; index < groups.size(); ++index)
    {
        auto group = groups[index];
        group->rebuildMesh();
    }
    groups.resize(first);
}
}

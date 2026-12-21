// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <memory>

class LLDrawInfo;
class LLGLSLShader;
class LLStochasticHistory;
template<class T> class LLPointer;

// Owned by LLPipeline on the display thread. No GL calls from destructors.
// The optional pass collects motion in the original opacity draw. Depth,
// shading, measurement and the final composite are shared with the viewer.
class LLStochasticMotion final
{
    struct Programs;
    struct Targets;
    std::unique_ptr<Programs> mPrograms;
    std::unique_ptr<Targets> mTargets;
    bool mCollecting = false;
    bool mResolve = false;
    bool mPublished = false;
    bool mHistory = false;

public:
    LLStochasticMotion();
    ~LLStochasticMotion();
    LLStochasticMotion(const LLStochasticMotion&) = delete;
    LLStochasticMotion& operator=(const LLStochasticMotion&) = delete;
    void loadShaders();
    void unloadShaders();
    void allocate(std::uint32_t width, std::uint32_t height);
    void release();

    void begin(const LLStochasticHistory& history, bool eligible);
    bool collecting() const { return mCollecting; }
    LLGLSLShader* opacity(LLGLSLShader* ordinary);
    void submit(LLGLSLShader& shader, const LLPointer<LLDrawInfo>* first,
                std::uint32_t count, bool verified);
    void endOpacity();

    LLGLSLShader& resolve(LLGLSLShader& ordinary);
    void bindHistory(LLGLSLShader& shader, std::uint32_t depth);
    void endFrame(LLGLSLShader& shader, std::uint32_t depth);
};

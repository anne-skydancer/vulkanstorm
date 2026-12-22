// SPDX-License-Identifier: GPL-3.0-or-later
#include "llviewerprecompiledheaders.h"
#include "llstochasticmotion.h"
#include "llgeometrydevice.h"

#if LL_HAS_GL46_DEVICE
#include "llgl46entry.h"
#include "llglslshader.h"
#include "llimagegl.h"
#include "llrender.h"
#include "llspatialpartition.h"
#include "llstochastichistory.h"
#include "llsurfacebindings.h"
#include "llviewershadermgr.h"
#include "llvoavatar.h"
#include "glm/gtc/type_ptr.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <new>
#include <type_traits>

namespace
{
// The viewer adds lighting flags after linking the alpha programs so the
// draw can set up its lamps. Link with the same original feature selection.
void configure(LLGLSLShader& shader, const LLGLSLShader& original)
{
    shader.mName = "Motion " + original.mName;
    shader.mFeatures = original.mFeatures;
    shader.mDefines = original.mDefines;
    shader.mShaderFiles = original.mShaderFiles;
    shader.mShaderLevel = original.mShaderLevel;
    shader.mShaderGroup = original.mShaderGroup;
}

bool checkImages(const LLGLSLShader& shader, bool resolve)
{
    const char* names[] = { "motionX", "motionY", "motionIdentity", "priorIdentity" };
    for (GLint i = 0; i < (resolve ? 4 : 3); ++i)
    {
        const GLint location = glGetUniformLocation(shader.mProgramObject, names[i]);
        if (location < 0) return false;
        GLint binding = 0;
        glGetUniformiv(shader.mProgramObject, location, &binding);
        if (binding != i + 1) return false;
    }
    return true;
}

struct Opacity
{
    LLGLSLShader* original = nullptr;
    LLGLSLShader shader;
    GLint valid = -1, key = -1, palette = -1, modelView = -1, projection = -1, size = -1;
    U32 uploaded = 0;

    bool link(LLGLSLShader* program)
    {
        if (!program || !program->mProgramObject) return false;
        original = program;
        configure(shader, *program);
        const bool isMeshStore = program->mIsMeshStoreProgram;
        shader.mIsMeshStoreProgram = isMeshStore;
        shader.mFeatures.hasLighting = false;
        shader.mFeatures.calculatesLighting = false;
        if (isMeshStore)
        {
            // Single-unit MeshStore vertex shaders inline ALPHA_MOTION in one GL compilation unit
            // to preserve GLSL 4.60 §4.8.1 invariant gl_Position across passes.
            shader.mFeatures.hasObjectSkinning = false;
            shader.addPermutation("ALPHA_MOTION", "1");
            shader.addPermutation("main", "alpha_motion_surface");
            shader.addPermutation("alpha_stochastic_mask", "alpha_motion_mask");
            shader.addPermutation("MAX_JOINTS_PER_MESH_OBJECT", std::to_string(LL_MAX_JOINTS_PER_MESH_OBJECT));
            shader.mShaderFiles.emplace_back("slang/motion/alphaMotionF.glsl", GL_FRAGMENT_SHADER);
        }
        else
        {
            shader.addPermutation("main", "alpha_motion_surface");
            shader.addPermutation("alpha_stochastic_mask", "alpha_motion_mask");
            shader.addPermutation("MAX_JOINTS_PER_MESH_OBJECT", std::to_string(LL_MAX_JOINTS_PER_MESH_OBJECT));
            shader.mShaderFiles.emplace_back("deferred/alphaStochasticMotionV.glsl", GL_VERTEX_SHADER);
            shader.mShaderFiles.emplace_back("slang/motion/alphaMotionF.glsl", GL_FRAGMENT_SHADER);
        }
        if (!shader.createShader() || shader.mShaderLevel != program->mShaderLevel ||
            shader.mAttributeMask != program->mAttributeMask ||
            shader.getTextureChannel(LLShaderMgr::STOCH_MASKS) < 0 || !checkImages(shader, false))
            return false;
        shader.mFeatures.hasLighting = program->mFeatures.hasLighting;
        shader.mFeatures.calculatesLighting = program->mFeatures.calculatesLighting;
        shader.mFeatures.hasObjectSkinning = program->mFeatures.hasObjectSkinning;
        const GLuint handle = shader.mProgramObject;
        valid = glGetUniformLocation(handle, "motionValid");
        key = glGetUniformLocation(handle, "motionKey");
        modelView = glGetUniformLocation(handle, "motionModelView");
        projection = glGetUniformLocation(handle, "motionProjection");
        size = glGetUniformLocation(handle, "motionSize");
        palette = glGetUniformLocation(handle, "motionPalette[0]");
        return valid >= 0 && key >= 0 && modelView >= 0 && projection >= 0 && size >= 0 &&
               (palette >= 0) == bool(program->mFeatures.hasObjectSkinning);
    }
};

// A frame stores only values. No LLDrawInfo, viewer pointer or mapped
// palette survives the submission. Texture names alone can be recycled.
constexpr U32 SLOT_COUNT = 2048;
constexpr U32 RUN_LIMIT = 20;
constexpr U32 MAX_RECORD_BYTES = 2u << 20;
constexpr U32 MAX_PALETTE_FLOATS = (2u << 20) / sizeof(F32);

struct Run
{
    U32 start, size;
};

struct Group
{
    U64 revision, skin;
    LLUUID avatar, mesh;
    glm::mat4 modelView, projection;
    U32 joints, palette, count;
    Run runs[RUN_LIMIT];

    bool matches(const Group& other) const
    {
        return revision == other.revision && skin == other.skin &&
               avatar == other.avatar && mesh == other.mesh && joints == other.joints;
    }
};

// Only the written prefix of each arena is used. A full table, pose
// arena or run record rejects the affected fragments without evicting
// earlier draws or changing how they are submitted.
struct Frame
{
    Group groups[SLOT_COUNT];
    bool occupied[SLOT_COUNT];
    U8 records[MAX_RECORD_BYTES];
    F32 matrices[MAX_PALETTE_FLOATS];
    U32 bytes, floats;

    void reset()
    {
        std::fill_n(occupied, SLOT_COUNT, false);
        bytes = floats = 0;
    }

    template<class T>
    bool append(const T& value)
    {
        static_assert(std::is_trivially_copyable_v<T>);
        if (sizeof(T) > MAX_RECORD_BYTES - bytes) return false;
        std::memcpy(records + bytes, &value, sizeof(T));
        bytes += U32(sizeof(T));
        return true;
    }

    bool texture(const LLViewerTexture* texture)
    {
        if (!append(bool(texture))) return false;
        if (!texture) return true;
        const auto type = texture->getType();
        if ((type != LLViewerTexture::FETCHED_TEXTURE && type != LLViewerTexture::LOD_TEXTURE) ||
            texture->getID().isNull() || texture->hasParcelMedia() || !texture->getGLTexture() ||
            !texture->getTexName() || texture->getDiscardLevel() < 0) return false;
        return append(texture->getID().mData) && append(texture->getTexName()) &&
               append(texture->getDiscardLevel()) && append(texture->getAddressMode());
    }

    bool material(const LLDrawInfo& draw)
    {
        if (!append(draw.mMaterialID.mData) || !append(draw.mShaderMask) || !append(draw.mFullbright) ||
            !append(draw.mStochasticRank) || !append(draw.mFaceTextureUnits) ||
            !append(draw.mSpecColor.mV) || !append(draw.mEnvIntensity) ||
            !append(draw.mAlphaMaskCutoff) || !append(draw.mDiffuseAlphaMode) ||
            !append(bool(draw.mGLTFMaterial)) || !append(bool(draw.mMaterial))) return false;
        if (draw.mGLTFMaterial)
        {
            const auto& mat = *draw.mGLTFMaterial;
            const llsurface::Pbr params(mat, draw.mTexture.get());
            return append(mat.mDoubleSided) && append(params.cutoff) && append(params.metallic) &&
                   append(params.roughness) && append(params.emissive) && append(params.transforms) &&
                   texture(params.base) && texture(params.emission) && texture(mat.mNormalTexture.get()) &&
                   texture(mat.mMetallicRoughnessTexture.get());
        }
        if (!texture(draw.mNormalMap.get()) || !texture(draw.mSpecularMap.get()) ||
            !append(draw.mTextureList.size())) return false;
        if (draw.mTextureList.size() <= 1) return texture(draw.mTexture.get());
        for (const auto& image : draw.mTextureList)
            if (!texture(image.get())) return false;
        return true;
    }

    bool record(Run& run, const LLPointer<LLDrawInfo>* first, U32 count, GLuint program)
    {
        run = { bytes, 0 };
        if (!append(program) || !append(count) || !material(**first)) return false;
        for (U32 i = 0; i < count; ++i)
        {
            const LLDrawInfo& draw = *first[i];
            const auto revision = draw.mMeshBinding.valid
                ? draw.mMeshBinding.motionRevisionKey()
                : (draw.mVertexBuffer ? draw.mVertexBuffer->publishedRevision() : 0ull);
            const U32 startV = draw.mMeshBinding.valid ? draw.mMeshBinding.slice.vertex : draw.mStart;
            const U32 endV = draw.mMeshBinding.valid
                ? (draw.mMeshBinding.slice.vertex + draw.mMeshBinding.slice.vertices - 1u)
                : draw.mEnd;
            const U32 offI = draw.mMeshBinding.valid ? draw.mMeshBinding.slice.index : draw.mOffset;
            if (!revision || !append(revision) || !append(startV) || !append(endV) ||
                !append(offI) || !append(draw.mCount) || !append(draw.mStochasticSeed) ||
                !append(draw.mMaterialID.mData)) return false;
        }
        run.size = bytes - run.start;
        return true;
    }

    // Rigid runs share the same published vertex data. A rigged group
    // instead belongs to one avatar and one mesh palette. Hashing only
    // chooses a slot. Exact values and every submitted range are compared.
    U32 group(const LLDrawInfo& head)
    {
        if (bool(head.mAvatar) != bool(head.mSkinInfo)) return SLOT_COUNT;
        const bool rigged = bool(head.mAvatar);
        const LLUUID& avatar = rigged ? head.mAvatar->getID() : LLUUID::null;
        const LLUUID& mesh = rigged ? head.mSkinInfo->mMeshID : LLUUID::null;
        const U64 skin = rigged ? head.mSkinInfo->mHash : 0;
        const U64 revision = rigged ? 0 : (head.mMeshBinding.valid
            ? head.mMeshBinding.motionRevisionKey()
            : (head.mVertexBuffer ? head.mVertexBuffer->publishedRevision() : 0ull));
        if (rigged ? (avatar.isNull() || mesh.isNull()) : !revision) return SLOT_COUNT;
        const U64 hash = rigged ? avatar.getDigest64() ^ skin : revision;
        const auto& mv = gGL.getModelviewMatrix();
        const auto& projection = gGL.getProjectionMatrix();
        U32 joints = 0;
        const F32* data = nullptr;
        if (rigged)
        {
            const auto& pose = head.mAvatar.get()->updateSkinInfoMatrixPalette(head.mSkinInfo);
            if (pose.mFrame != gFrameCount || pose.mMatrixPalette.empty() ||
                pose.mMatrixPalette.size() > LL_MAX_JOINTS_PER_MESH_OBJECT ||
                pose.mGLMp.size() != pose.mMatrixPalette.size() * 12) return SLOT_COUNT;
            joints = U32(pose.mMatrixPalette.size());
            data = pose.mGLMp.data();
        }
        for (U32 i = 0; i < 8; ++i)
        {
            const U32 slot = U32(hash + i) % SLOT_COUNT;
            auto& g = groups[slot];
            if (occupied[slot])
            {
                if (g.revision != revision || g.skin != skin || g.avatar != avatar || g.mesh != mesh) continue;
                if (g.joints != joints || g.modelView != mv || g.projection != projection ||
                    (joints && std::memcmp(data, matrices + g.palette, joints * 12 * sizeof(F32)))) return SLOT_COUNT;
                return slot;
            }
            if (joints * 12 > MAX_PALETTE_FLOATS - floats) return SLOT_COUNT;
            if (joints)
            {
                for (U32 j = 0; j < joints * 12; ++j)
                    if (!std::isfinite(data[j])) return SLOT_COUNT;
                std::memcpy(matrices + floats, data, joints * 12 * sizeof(F32));
            }
            occupied[slot] = true;
            g.revision = revision;
            g.avatar = avatar;
            g.mesh = mesh;
            g.skin = skin;
            g.modelView = mv;
            g.projection = projection;
            g.joints = joints;
            g.palette = floats;
            floats += joints * 12;
            g.count = 0;
            return slot;
        }
        return SLOT_COUNT;
    }
};
}

struct LLStochasticMotion::Programs
{
    std::vector<Opacity> opacity;
    LLGLSLShader blend;

    bool link()
    {
        std::vector<LLGLSLShader*> targets;
        targets.reserve((6 + LLMaterial::SHADER_COUNT / 2) * 3);
        auto addWithMeshVariants = [&](LLGLSLShader* stoch)
        {
            if (!stoch) return;
            targets.push_back(stoch);
            if (stoch->mMeshInstancedVariant && stoch->mMeshInstancedVariant->isComplete())
            {
                targets.push_back(stoch->mMeshInstancedVariant);
            }
            if (stoch->mMeshPulledVariant && stoch->mMeshPulledVariant->isComplete())
            {
                targets.push_back(stoch->mMeshPulledVariant);
            }
        };

        for (auto* base : { &gDeferredAlphaProgram, &gDeferredFullbrightAlphaMaskAlphaProgram,
                            &gDeferredPBRAlphaProgram })
        {
            if (!base->mRiggedVariant || !base->mStochasticVariant || !base->mRiggedVariant->mStochasticVariant)
            {
                return false;
            }
            addWithMeshVariants(base->mStochasticVariant);
            addWithMeshVariants(base->mRiggedVariant->mStochasticVariant);
        }
        for (U32 i = 0; i < LLMaterial::SHADER_COUNT * 2; ++i)
        {
            if ((i & 3) == LLMaterial::DIFFUSE_ALPHA_MODE_BLEND)
            {
                if (!gDeferredMaterialProgram[i].mStochasticVariant) return false;
                addWithMeshVariants(gDeferredMaterialProgram[i].mStochasticVariant);
            }
        }

        opacity.resize(targets.size());
        for (size_t i = 0; i < targets.size(); ++i)
        {
            if (!opacity[i].link(targets[i]))
            {
                return false;
            }
        }
        configure(blend, gAlphaStochasticResolveProgram);
        blend.addPermutation("ALPHA_MOTION", "1");
        return blend.createShader() && checkImages(blend, true) &&
               glGetUniformLocation(blend.mProgramObject, "motionHistory") >= 0 &&
               blend.getTextureChannel(LLShaderMgr::DEFERRED_DEPTH) >= 0 &&
               blend.getTextureChannel(LLShaderMgr::SCENE_DEPTH) >= 0;
    }
};

struct LLStochasticMotion::Targets
{
    Frame frames[2];
    U32 width, height, x, y, identity[2], depth, write;
};

void LLStochasticMotion::loadShaders()
{
    unloadShaders();
    if (gGLManager.mGLVersion < 4.59f || !LL_GL46_ENTRY(glBindImageTexture) ||
        !LL_GL46_ENTRY(glClearTexImage) || !LL_GL46_ENTRY(glCopyImageSubData) ||
        !LL_GL46_ENTRY(glMemoryBarrier) || !LL_GL46_ENTRY(glGetUniformiv) ||
        !LL_GL46_ENTRY(glUniform1ui) || !LL_GL46_ENTRY(glUniformMatrix3x4fv)) return;
    GLint images = 0;
    glGetIntegerv(GL_MAX_FRAGMENT_IMAGE_UNIFORMS, &images);
    if (images < 4) return;
    mPrograms.reset(new (std::nothrow) Programs);
    if (!mPrograms || !mPrograms->link())
    {
        LL_WARNS("Shader") << "Alpha motion shaders unavailable, keeping ordinary stochastic passes" << LL_ENDL;
        unloadShaders();
    }
}

void LLStochasticMotion::unloadShaders()
{
    release();
    if (mPrograms)
    {
        for (auto& entry : mPrograms->opacity) entry.shader.unload();
        mPrograms->blend.unload();
        mPrograms.reset();
    }
}

void LLStochasticMotion::allocate(U32 width, U32 height)
{
    release();
    // At most 20 B/px (158.21 MiB at 3840 x 2160). Targets follow the
    // existing temporal history allocation, never the per-draw path.
    if (!mPrograms || !width || !height || gGLManager.mGLMaxTextureSize <= 0 ||
        std::max(width, height) > U32(gGLManager.mGLMaxTextureSize) ||
        U64(width) * height > 3840u * 2160u) return;
    mTargets.reset(new (std::nothrow) Targets);
    if (!mTargets) return;
    auto& t = *mTargets;
    t.width = width;
    t.height = height;
    t.write = 0;
    t.depth = LLStochasticEngine::newTexture2D(GL_DEPTH_COMPONENT24, width, height, GL_R32F,
                                               nullptr, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT);
    bool ok = t.depth != 0;
    for (U32* image : { &t.x, &t.y, &t.identity[0], &t.identity[1] })
    {
        *image = ok ? LLStochasticEngine::newTexture2D(GL_R32UI, width, height, GL_R32F,
                                                       nullptr, GL_RED_INTEGER, GL_UNSIGNED_INT) : 0;
        ok = ok && *image;
    }
    if (!ok)
    {
        release();
        return;
    }
    LL_INFOS("Pipeline") << "Alpha motion ready " << width << "x" << height
                         << ", " << (U64(width) * height * 20) << " texture bytes, "
                         << sizeof(Targets) << " CPU bytes" << LL_ENDL;
}

void LLStochasticMotion::release()
{
    mPublished = mCollecting = mHistory = mResolve = false;
    if (!mTargets) return;
    auto& t = *mTargets;
    for (U32* image : { &t.x, &t.y, &t.identity[0], &t.identity[1], &t.depth })
        LLStochasticEngine::deleteTexture(*image);
    mTargets.reset();
}

void LLStochasticMotion::begin(const LLStochasticHistory& history, bool eligible)
{
    mHistory = mPublished && history.historyUsed();
    mPublished = mCollecting = mResolve = false;
    if (!eligible || !mTargets || !history.temporal() || !llgeometry::active()) return;
    auto& t = *mTargets;
    if (!history.matches(t.width, t.height)) return;
    t.frames[t.write].reset();
    for (auto& entry : mPrograms->opacity) entry.uploaded = 0;
    const GLuint empty = 0xffffffffu;
    GLuint unit = 1;
    for (U32 name : { t.x, t.y, t.identity[t.write] })
    {
        glClearTexImage(name, 0, GL_RED_INTEGER, GL_UNSIGNED_INT, &empty);
        glBindImageTexture(unit++, name, 0, GL_FALSE, 0, GL_READ_WRITE, GL_R32UI);
    }
    mCollecting = mResolve = true;
}

LLGLSLShader* LLStochasticMotion::opacity(LLGLSLShader* ordinary)
{
    if (mCollecting && ordinary)
    {
        for (auto& entry : mPrograms->opacity)
            if (entry.original == ordinary) return &entry.shader;
        // A newly introduced family cannot silently leave holes in the
        // proof of coverage. The complete original resolve is still valid.
        mResolve = false;
    }
    return ordinary;
}

void LLStochasticMotion::submit(LLGLSLShader& shader, const LLPointer<LLDrawInfo>* first,
                                U32 count, bool verified)
{
    if (!mCollecting) return;
    Opacity* draw = nullptr;
    for (auto& entry : mPrograms->opacity)
        if (&entry.shader == &shader) { draw = &entry; break; }
    if (!draw)
    {
        mResolve = false;
        return;
    }
    auto& t = *mTargets;
    auto& now = t.frames[t.write];
    const auto& last = t.frames[1 - t.write];
    const U32 slot = verified && count && count <= 32 ? now.group(**first) : SLOT_COUNT;
    U32 key = 0;
    GLint valid = 0;
    if (slot < SLOT_COUNT)
    {
        auto& current = now.groups[slot];
        if (current.count < RUN_LIMIT)
        {
            const U32 bit = current.count++;
            auto& run = current.runs[bit];
            if (now.record(run, first, count, shader.mProgramObject))
            {
                // Publish this identity even on first appearance. Only a
                // successful prior match can publish a displacement.
                key = ((slot + 1) << 20) | (1u << bit);
                const auto& old = last.groups[slot];
                if (mHistory && last.occupied[slot] && current.matches(old) && bit < old.count &&
                    run.size == old.runs[bit].size &&
                    !std::memcmp(now.records + run.start, last.records + old.runs[bit].start, run.size))
                {
                    if (draw->uploaded != slot + 1)
                    {
                        glUniformMatrix4fv(draw->modelView, 1, GL_FALSE, glm::value_ptr(old.modelView));
                        glUniformMatrix4fv(draw->projection, 1, GL_FALSE, glm::value_ptr(old.projection));
                        if (old.joints)
                            glUniformMatrix3x4fv(draw->palette, GLsizei(old.joints), GL_FALSE,
                                                 last.matrices + old.palette);
                        draw->uploaded = slot + 1;
                    }
                    valid = old.joints ? GLint(old.joints) : 1;
                }
            }
        }
    }
    // Never route packed 32-bit identity through the float uniform cache.
    glUniform1ui(draw->key, key);
    glUniform1i(draw->valid, valid);
    glUniform2f(draw->size, F32(t.width), F32(t.height));
}

void LLStochasticMotion::endOpacity()
{
    if (!mCollecting) return;
    // The blend reads via imageLoad. Later displays clear these same
    // images with texture updates. Neither operation is a framebuffer read.
    glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_UPDATE_BARRIER_BIT);
    for (GLuint i = 1; i <= 3; ++i)
        glBindImageTexture(i, 0, 0, GL_FALSE, 0, GL_READ_WRITE, GL_R32UI);
    mCollecting = false;
}

LLGLSLShader& LLStochasticMotion::resolve(LLGLSLShader& ordinary)
{
    return mResolve ? mPrograms->blend : ordinary;
}

void LLStochasticMotion::bindHistory(LLGLSLShader& shader, U32 depth)
{
    if (!mResolve) return;
    auto& t = *mTargets;
    GLuint unit = 1;
    for (U32 name : { t.x, t.y, t.identity[t.write], t.identity[1 - t.write] })
        glBindImageTexture(unit++, name, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32UI);
    const auto bind = [&](S32 role, U32 name)
    {
        const S32 channel = shader.enableTexture(role, LLTexUnit::TT_TEXTURE);
        gGL.getTexUnit(channel)->bindManual(LLTexUnit::TT_TEXTURE, name);
    };
    bind(LLShaderMgr::DEFERRED_DEPTH, depth);
    bind(LLShaderMgr::SCENE_DEPTH, t.depth);
    static const LLStaticHashedString history("motionHistory");
    shader.uniform1i(history, mHistory ? 1 : 0);
}

void LLStochasticMotion::endFrame(LLGLSLShader& shader, U32 depth)
{
    if (!mResolve) return;
    auto& t = *mTargets;
    shader.unbindTexture(LLShaderMgr::DEFERRED_DEPTH);
    shader.unbindTexture(LLShaderMgr::SCENE_DEPTH);
    for (GLuint i = 1; i <= 4; ++i)
        glBindImageTexture(i, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32UI);
    // Copy D24 before the subsequent rigged depth restore. Only the
    // completed blend publishes this frame's identity, camera and pose.
    glCopyImageSubData(depth, GL_TEXTURE_2D, 0, 0, 0, 0,
                       t.depth, GL_TEXTURE_2D, 0, 0, 0, 0, t.width, t.height, 1);
    t.write = 1 - t.write;
    mPublished = true;
    mResolve = false;
}
#else
struct LLStochasticMotion::Programs {};
struct LLStochasticMotion::Targets {};
void LLStochasticMotion::loadShaders() {}
void LLStochasticMotion::unloadShaders() {}
void LLStochasticMotion::allocate(std::uint32_t, std::uint32_t) {}
void LLStochasticMotion::release() {}
void LLStochasticMotion::begin(const LLStochasticHistory&, bool) {}
LLGLSLShader* LLStochasticMotion::opacity(LLGLSLShader* shader) { return shader; }
void LLStochasticMotion::submit(LLGLSLShader&, const LLPointer<LLDrawInfo>*, std::uint32_t, bool) {}
void LLStochasticMotion::endOpacity() {}
LLGLSLShader& LLStochasticMotion::resolve(LLGLSLShader& shader) { return shader; }
void LLStochasticMotion::bindHistory(LLGLSLShader&, std::uint32_t) {}
void LLStochasticMotion::endFrame(LLGLSLShader&, std::uint32_t) {}
#endif

LLStochasticMotion::LLStochasticMotion() = default;
LLStochasticMotion::~LLStochasticMotion() = default;

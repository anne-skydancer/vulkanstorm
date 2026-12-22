# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the actual shader ownership and retry paths without a window or GPU.

The fixture substitutes shader compilation, link outcomes and GL object lifetime.
The loader's ownership and recursion, attachment, program creation, fallback,
unload and registry cleanup come from the viewer sources.
"""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
RENDER = ROOT / 'indra/llrender'
VIEWER = ROOT / 'indra/newview'

STUBS = r'''
#include <algorithm>
#include <cassert>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>
#include "llslanggbuffer.inl"
#include "llslangroutes.h"
using namespace std;
using S32 = int;
using U32 = unsigned;
using GLuint = unsigned;
using GLenum = unsigned;
enum { GL_VERTEX_SHADER, GL_FRAGMENT_SHADER };
#define LL_DEBUGS(tag) if (false) std::cerr
#define LL_SHADER_LOADING_WARNS() if (false) std::cerr
#define LL_WARNS(tag) if (false) std::cerr
#define LL_INFOS(tag) if (false) std::cerr
#define LL_ENDL std::endl
#define LL_PROFILE_ZONE_SCOPED_CATEGORY_SHADER
#define llassert_always assert
#define llassert assert
#define llmax std::max
namespace LLRender { enum { NUM_MATRIX_MODES = 1 }; bool sGLCoreProfile = true; }
struct { float mGLVersion = 4.6f; } gGLManager;
struct {
    bool mShadersLoaded = true;
    struct {
        unsigned releases = 0;
        void unloadShaders() { ++releases; }
    } mAlphaSTMotion;
} gPipeline;
bool sLampShadersReady = true, sLocalCastersReady = true, gAlphaStochasticShadersReady = true;
bool sPacketLampsReady = true, sTransmissionReady = true;
namespace llmeshdraw {
    unsigned releases = 0;
    void unloadMeshStoreCompanions() noexcept { ++releases; }
}
enum { SHADER_LIGHTING, SHADER_OBJECT, SHADER_AVATAR, SHADER_ENVIRONMENT, SHADER_WATER,
       SHADER_INTERFACE, SHADER_EFFECT, SHADER_WINDLIGHT };

// A delete request is deferred until the last program releases the stage.
struct Stage { int attachments = 0; bool deleted = false; };
map<GLuint, Stage> stages;
map<GLuint, set<GLuint>> programs;
GLuint serial = 0;
GLuint glCreateProgram() { programs[++serial]; return serial; }
bool glIsShader(GLuint id) { return stages.count(id); }
void glAttachShader(GLuint p, GLuint id) {
    assert(glIsShader(id) && programs.at(p).insert(id).second);
    ++stages.at(id).attachments;
}
void glDeleteShader(GLuint id) {
    auto& stage = stages.at(id);
    assert(!stage.deleted);
    stage.deleted = true;
    if (!stage.attachments) stages.erase(id);
}
void glDeleteProgram(GLuint p) {
    for (GLuint id : programs.at(p)) {
        auto& stage = stages.at(id);
        if (--stage.attachments == 0 && stage.deleted) stages.erase(id);
    }
    programs.erase(p);
}
void glDeleteQueries(int, GLuint*) { assert(false); }
void stop_glerror() {}
void glGetError() {}

enum class Fault { None, Missing, CompileOnce, LinkOnce, Reject, Warm, AllLinks };
Fault fault;
int attempts;
const string vertex = "objects/indexedTextureV.glsl";
const string fragment = "deferred/globalF.glsl";
const string original = "deferred/diffuseIndexedF.glsl";
struct LLGLSLShader;
struct LLShaderMgr {
    bool mProbeDebugClass3 = false;
    map<string, GLuint> mVertexShaderObjects, mFragmentShaderObjects;
    vector<string> mReservedUniforms;
    static LLShaderMgr* instance();
    void deleteShaderObjects();
    bool attachShaderFeatures(LLGLSLShader*);
    bool loadCachedProgramBinary(LLGLSLShader*) { ++attempts; return fault == Fault::Warm; }
'''

PROGRAM = r'''
};
struct LLViewerShaderMgr : LLShaderMgr {
    int mShaderLevel[8] = {};
    void unloadShaders();
    void retryBasicShaders();
    void loadBasicShaders() {
        // A diagnostic retry must not overwrite handles from the partial set.
        assert(stages.empty() && mVertexShaderObjects.empty() && mFragmentShaderObjects.empty());
    }
} manager;
LLShaderMgr* LLShaderMgr::instance() { return &manager; }

struct LLShaderFeatures { int mIndexedTextureChannels = 4; bool attachNothing = false; };
using LLStaticHashedString = string;
string llformat(const char*, int i) { return to_string(i); }
struct LLGLSLShader {
    static inline set<LLGLSLShader*> sInstances;
    static constexpr int sIndexedTextureChannels = 4;
    string mName;
    vector<pair<string, GLenum>> mShaderFiles{{"diffuseV", GL_VERTEX_SHADER}, {original, GL_FRAGMENT_SHADER}};
    map<string, string> mDefines;
    LLShaderFeatures mFeatures;
    int mShaderLevel = 3, mShaderHash = 0, mActiveTextureChannels = 0;
    bool mUsingBinaryProgram = false;
    GLuint mProgramObject = 0, mTimerQuery = 0, mSamplesQuery = 0, mPrimitivesQuery = 0;
    U32 mMatHash[1], mLightHash;
    vector<int> mAttribute, mTexture, mUniform;
    bool createShader();
    bool linkProgramVariant(bool);
    bool mSlangRoutes = false;
    void unload();
    void unloadInternal();
    void attachObject(GLuint);
    bool attachVertexObject(string);
    bool attachFragmentObject(string);
    int hash() { return 0; }
    bool mapAttributes() {
        return fault != Fault::AllLinks && !(fault == Fault::LinkOnce && attempts == 1);
    }
    bool mapUniforms() { return true; }
    void bind() {}
    void unbind() {}
    template<typename T> void uniform1i(T, int) {}
};
bool LLShaderMgr::attachShaderFeatures(LLGLSLShader* shader) {
    return shader->attachVertexObject(vertex) && shader->attachFragmentObject(fragment);
}
static bool validateSurface(LLGLSLShader&, const llgbuffer::Layout&, bool) {
    return fault != Fault::Reject;
}
static bool loadWorldVertex(LLGLSLShader&, const llgbuffer::Layout&, bool) {
    assert(false && "Indexed diffuse cannot enter the PBR vertex path");
    return false;
}
'''

COMPILE = r'''
    const S32 try_gpu_class = shader_level;
    const S32 gpu_class = shader_level;
    if (shader_level <= 0 || (fault == Fault::Missing && filename == llgbuffer::indexed.base.fragment))
        return 0;
    GLuint ret = 0;
    if (!(fault == Fault::CompileOnce && attempts == 1 && filename == "diffuseV" && shader_level == 3)) {
        ret = ++serial;
        stages.emplace(ret, Stage{});
    }
'''

CHECKS = r'''
void run(Fault injected) {
    attempts = 0;
    fault = injected;
    int level = 3;
    GLuint v = manager.loadShaderFile(vertex, level, GL_VERTEX_SHADER);
    GLuint f = manager.loadShaderFile(fragment, level, GL_FRAGMENT_SHADER);
    LLGLSLShader first, second;
    const bool success = fault != Fault::AllLinks;
    assert(loadSurface(first, llgbuffer::indexed) == success);
    const bool fallback = fault != Fault::None && fault != Fault::Warm;
    assert((attempts > 1) == fallback);
    assert(first.mShaderFiles[1].first == (fallback ? original : llgbuffer::indexed.base.fragment));
    if (success) assert(first.mShaderLevel == 3);

    // The failed first user must not invalidate shared stages or register
    // any private file, including the one compiled at a lower class.
    assert(manager.mVertexShaderObjects.size() == 1 && manager.mVertexShaderObjects.at(vertex) == v);
    assert(manager.mFragmentShaderObjects.size() == 1 && manager.mFragmentShaderObjects.at(fragment) == f);
    assert(!stages.at(v).deleted && !stages.at(f).deleted);
    const bool source = success && fault != Fault::Warm;
    assert(programs.size() == unsigned(success) && stages.size() == (source ? 4u : 2u));
    assert(stages.at(v).attachments == int(source) && stages.at(f).attachments == int(source));
    if (source) {
        fault = Fault::None;
        assert(loadSurface(second, llgbuffer::indexed));
        assert(stages.size() == 6 && stages.at(v).attachments == 2);
        first.unload();
        assert(stages.size() == 4 && stages.at(v).attachments == 1);
    }
    const auto releases = gPipeline.mAlphaSTMotion.releases;
    const auto mesh_releases = llmeshdraw::releases;
    manager.unloadShaders();
    assert(!sPacketLampsReady && !sTransmissionReady);
    assert(gPipeline.mAlphaSTMotion.releases == releases + 1);
    assert(llmeshdraw::releases == mesh_releases + 1);
    assert(manager.mVertexShaderObjects.empty() && manager.mFragmentShaderObjects.empty());
    assert(LLGLSLShader::sInstances.empty() && programs.empty() && stages.empty());
}
int main() {
    int level = 1;
    manager.loadShaderFile(vertex, level, GL_VERTEX_SHADER);
    manager.retryBasicShaders();
    for (Fault f : {Fault::Missing, Fault::CompileOnce, Fault::LinkOnce, Fault::Reject,
                    Fault::AllLinks, Fault::Warm, Fault::None}) run(f);
    manager.unloadShaders();
    // An optional object-skin link failure must retry the exact surface
    // class with its original helper, before any level or fragment fallback.
    manager.loadShaderFile(vertex, level, GL_VERTEX_SHADER);
    manager.loadShaderFile(fragment, level, GL_FRAGMENT_SHADER);
    LLGLSLShader rigged;
    rigged.mDefines["LL_POSE_RING_V1"] = "1";
    rigged.mDefines["HAS_SKIN"] = "1";
    attempts = 0;
    fault = Fault::LinkOnce;
    assert(loadSurface(rigged, llgbuffer::indexed));
    assert(attempts == 2 && rigged.mShaderLevel == 3 && rigged.mDefines.count("HAS_SKIN"));
    assert(!rigged.mDefines.count("LL_POSE_RING_V1"));
    assert(rigged.mShaderFiles[1].first == llgbuffer::indexed.base.fragment);
    manager.unloadShaders();
    const string ui = "interface/uiV.glsl";
    assert(llslang::find(llslang::stages, ui, 1));
    assert(!llslang::find(llslang::stages, "interface/reflectionprobeF.glsl", 1));
    assert(!llslang::find(llslang::stages, "interface/copyF.glsl", 3));
    assert(llslang::find(llslang::helpers, "avatar/objectSkinV.glsl#ring", 1));
    // Both families also have class-one diagnostic colours. A missing
    // higher-class registration would compile successfully and draw pink.
    auto fragmentRoute = [](const char* path, int level) {
        const char* mapped = llslang::find(llslang::stages, path, level);
        assert(mapped);
        return string(mapped);
    };
    assert(fragmentRoute("deferred/pbralphaF.glsl", 1) == "slang/unlit/pbralphaF.glsl");
    assert(fragmentRoute("deferred/pbralphaF.glsl", 2) == "slang/pbr_alpha/pbralphaF.glsl");
    assert(fragmentRoute("deferred/pbralphaF.glsl", 3) == "slang/pbr_alpha/pbralphaF.glsl");
    assert(fragmentRoute("deferred/materialF.glsl", 2) == "slang/unlit/materialF.glsl");
    assert(fragmentRoute("deferred/materialF.glsl", 3) == "slang/material_blend/materialF.glsl");
    assert(fragmentRoute("deferred/alphaF.glsl", 2) == "slang/legacy_alpha/alphaF.glsl");
    vector<string> lines{"// License\n", "#version 460\n", "void main() {}\n"};
    map<string,string> flags{{"HAS_SKIN","1"},{"main","alpha_motion_surface"},{"PROBE_FILTER_SAMPLES","4"}};
    assert(llslang::specialize("slang/interface/uiV.glsl",flags,lines));
    assert(lines[1]=="#version 460\n#define HAS_SKIN 1\n#define PROBE_FILTER_SAMPLES 4\n");
    assert(llslang::specialize("slang/motion/alphaMotionF.glsl",flags,lines));
    assert(lines[1].find("main")==string::npos);
    flags["alpha_stochastic_mask"]="alpha_motion_mask";
    flags["ALPHA_STOCHASTIC"]="1";
    for (const string path : {"slang/unlit/fullbrightF.glsl", "slang/legacy_alpha/alphaF.glsl",
                              "slang/pbr_alpha/pbralphaF.glsl", "slang/material_blend/materialF.glsl",
                              "slang/motion/alphaMotionF.glsl"}) {
        vector<string> src{"#version 460\n", "void main() {}\n"};
        assert(llslang::specialize(path, flags, src, true));
        const bool surface = path != "slang/motion/alphaMotionF.glsl";
        assert((src.front().find("#define main alpha_motion_surface\n")!=string::npos)==surface);
        assert((src.front().find("#define alpha_stochastic_mask alpha_motion_mask\n")!=string::npos)==surface);
        assert((src.front().find("#define ALPHA_STOCHASTIC 1\n")!=string::npos)==surface);
        assert(src.front().find("HAS_SKIN")==string::npos);
    }
    vector<string> water{"#version 460\n"};
    assert(llslang::specialize("slang/air/waterF.glsl", {{"SHORELINE_FADE","1"}}, water, true));
    assert(water.front()=="#version 460\n#define SHORELINE_FADE 1\n");
    const auto indexed = llslang::libraryKey(vertex);
    auto cacheKey = [](const map<string, GLuint>& objects, char stage) {
        struct Key {
            string value;
            void update(const char* data, size_t count) { value.append(data, count); }
        } key;
        llslang::hashLibraries(key, objects, stage);
        return key.value;
    };
    const string complete = cacheKey({{indexed, 1}, {vertex, 2}}, 'V');
    assert(complete == cacheKey({{indexed, 23}, {vertex, 17}}, 'V'));
    assert(complete != cacheKey({{vertex, 2}}, 'V'));
    assert(complete != cacheKey({{indexed, 1}, {vertex, 2}}, 'F'));
    assert(llslang::find(llslang::helpers, vertex, level));
    for (auto injected : {Fault::LinkOnce, Fault::Warm, Fault::None}) {
        manager.loadShaderFile(vertex, level, GL_VERTEX_SHADER);
        manager.loadShaderFile(indexed, level, GL_VERTEX_SHADER);
        manager.loadShaderFile(fragment, level, GL_FRAGMENT_SHADER);
        manager.loadShaderFile("deferred/reflectionProbeF.glsl", level, GL_FRAGMENT_SHADER);
        assert(!manager.mProbeDebugClass3);
        LLGLSLShader stage;
        stage.mShaderFiles[0].first=ui;
        fault=injected;
        attempts=0;
        assert(stage.createShader() && stage.mShaderLevel==3 && stage.mShaderFiles[0].first==ui);
        assert(stage.mSlangRoutes==(injected!=Fault::LinkOnce));
        assert(attempts==(injected==Fault::LinkOnce?2:1));
        assert(stages.at(manager.mVertexShaderObjects.at(indexed)).attachments == int(injected==Fault::None));
        assert(stages.at(manager.mVertexShaderObjects.at(vertex)).attachments == int(injected==Fault::LinkOnce));
        manager.unloadShaders();
        assert(LLGLSLShader::sInstances.empty() && programs.empty() && stages.empty());
    }
    manager.unloadShaders();
    assert(LLGLSLShader::sInstances.empty() && programs.empty() && stages.empty());
}
'''


def function(source, signature):
    start = source.index(signature)
    return source[start:source.index('\n}', start) + 2] + '\n'


def fixture():
    shader = (RENDER / 'llglslshader.cpp').read_text(encoding='utf-8-sig')
    header = (RENDER / 'llshadermgr.h').read_text(encoding='utf-8-sig')
    manager = (RENDER / 'llshadermgr.cpp').read_text(encoding='utf-8-sig')
    viewer = (VIEWER / 'llviewershadermgr.cpp').read_text(encoding='utf-8-sig')
    start = header.index('enum class ObjectUse')
    declaration = header[start:header.index(';', header.index('GLuint loadShaderFile(', start)) + 1]
    loader = function(manager, 'GLuint LLShaderMgr::loadShaderFile(')
    # Replace filesystem access and compilation, retaining the actual
    # registry insertion and recursive lower-class retry.
    loader = loader[:loader.index('{') + 1] + COMPILE + loader[loader.index('//successfully loaded'):]
    reload = function(viewer, 'void LLViewerShaderMgr::setShaders(')
    retry = reload.split('LLError::setDefaultLevel(LLError::LEVEL_DEBUG);', 1)[1]
    retry = retry[:retry.index('loadBasicShaders();') + len('loadBasicShaders();')]
    methods = ('void LLGLSLShader::unload(', 'void LLGLSLShader::unloadInternal(',
               'bool LLGLSLShader::attachVertexObject(', 'bool LLGLSLShader::attachFragmentObject(',
               'void LLGLSLShader::attachObject(', 'bool LLGLSLShader::createShader(',
               'bool LLGLSLShader::linkProgramVariant(')
    return (STUBS + declaration + PROGRAM + loader + function(manager, 'void LLShaderMgr::deleteShaderObjects(')
            + 'void LLViewerShaderMgr::retryBasicShaders() {' + retry + '}\n'
            + ''.join(function(shader, method) for method in methods)
            + function(viewer, 'void LLViewerShaderMgr::unloadShaders(')
            + function(viewer, 'static bool loadSurface(') + CHECKS)


class LifetimeTest(unittest.TestCase):
    def test_shader_ownership(self):
        compiler = shutil.which('clang++') or shutil.which('g++')
        self.assertIsNotNone(compiler)
        temp = ROOT / '.fixture-tmp'
        temp.mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory(dir=temp) as directory:
            path = Path(directory) / 'lifetime.cpp'
            path.write_text(fixture(), encoding='utf-8')
            exe = path.with_suffix('.exe')
            subprocess.run([compiler, '-std=c++17', '-Wall', '-Wextra', '-Werror', '-I', VIEWER, '-I', RENDER,
                            path, '-o', exe], check=True, timeout=120)
            subprocess.run([exe], check=True, timeout=30)


if __name__ == '__main__':
    unittest.main()

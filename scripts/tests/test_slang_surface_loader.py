# SPDX-License-Identifier: GPL-3.0-or-later
"""Compile the viewer's G-buffer selection and material loop with a simulated linker."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
VIEWER = ROOT / 'indra/newview'
TEMP = ROOT / '.fixture-tmp'
STUBS = r'''
#include <cassert>
#include <iostream>
#include <map>
#include <string>
#include <utility>
#include <vector>
#include "llslanggbuffer.inl"
#define LL_WARNS(tag) std::cerr
#define LL_INFOS(tag) std::cout
#define LL_ENDL std::endl
#define llassert assert
using std::make_pair;
using S32 = int;
using U32 = unsigned;
using GLuint = unsigned;
using GLint = int;
enum { GL_VERTEX_SHADER, GL_FRAGMENT_SHADER, SHADER_DEFERRED };
namespace LLVertexBuffer {
    enum { TYPE_VERTEX, TYPE_NORMAL, TYPE_TEXCOORD0, TYPE_COLOR = 6, TYPE_TANGENT = 8, TYPE_WEIGHT4 = 10 };
}
namespace LLShaderMgr { enum { DIFFUSE_MAP, BUMP_MAP, SPECULAR_MAP, EMISSIVE_MAP }; }
namespace LLMaterial { enum { SHADER_COUNT = 16, DIFFUSE_ALPHA_MODE_BLEND = 1 }; }
namespace LLRender { bool sGLCoreProfile = true; }
struct { float mGLVersion = 4.6f; } gGLManager;
std::string llformat(const char*, int value) { return std::to_string(value); }
std::string llformat(const char*, const char* name) { return std::string("Skinned ") + name; }

struct Driver {
    std::map<std::string, int> targets = {
        {"gbuffer_diffuse", 0}, {"gbuffer_specular", 1}, {"gbuffer_normal", 2}, {"gbuffer_emissive", -1}};
    std::string missing;
    int units[4] = {0, 1, 2, 3};
} driver;
int glGetFragDataLocation(GLuint program, const char* name) {
    assert(program == 17);
    return driver.targets.at(name);
}
int glGetUniformLocation(GLuint program, std::string name) {
    assert(program == 17);
    if (driver.missing == name) return -1;
    return name.rfind("tex", 0) == 0 ? name.at(3) - '0' : 10;
}
void glGetUniformiv(GLuint program, int loc, int* value) {
    assert(program == 17 && loc >= 0 && loc < 4);
    *value = driver.units[loc];
}

struct LLGLSLShader {
    std::string mName = "Material";
    std::vector<std::pair<std::string, unsigned>> mShaderFiles = {
        {"deferred/materialV.glsl", GL_VERTEX_SHADER}, {"deferred/materialF.glsl", GL_FRAGMENT_SHADER}};
    struct {
        int mIndexedTextureChannels = 0;
        bool hasObjectSkinning = false, hasAlphaMask = false, hasSrgb = false;
        bool calculatesAtmospherics = false, hasAtmospherics = false, hasGamma = false;
        bool hasShadows = false, hasReflectionProbes = false;
    } mFeatures;
    std::map<std::string, std::string> mDefines;
    LLGLSLShader* mRiggedVariant = nullptr;
    GLuint mProgramObject = 17;
    int mShaderLevel = 3, mShaderGroup = 7, position = 0, missingRole = -1;
    int channels[4] = {0, 1, 2, 3};
    bool generatedOK = true, originalOK = true, dropLevel = false;
    int missingInput = -1;
    bool vertexOK = true;
    std::vector<std::string> attempts, vertices;
    void clearPermutations() { mDefines.clear(); }
    void addPermutation(std::string key, std::string value) { mDefines[key] = value; }
    int getAttribLocation(int input) {
        return input == missingInput ? -1 : (input == LLVertexBuffer::TYPE_VERTEX ? position : input);
    }
    int getTextureChannel(int role) { return channels[role]; }
    int getUniformLocation(int role) { return role == missingRole ? -1 : role; }
    bool createShader() {
        assert(mShaderLevel == 3 && mFeatures.mIndexedTextureChannels != 99);
        const auto& path = mShaderFiles.at(mShaderFiles.size() == 1 ? 0 : 1).first;
        attempts.push_back(path);
        vertices.push_back(mShaderFiles[0].first);
        if (!vertexOK && vertices.back().rfind("slang/world/", 0) == 0) {
            mShaderLevel = 0;
            mFeatures.mIndexedTextureChannels = 99;
            mDefines.erase("LL_POSE_RING_V1");
            return false;
        }
        if (path.rfind("slang/", 0) != 0) return originalOK;
        if (!generatedOK || dropLevel) {
            mShaderLevel = generatedOK ? 2 : 0;
            mFeatures.mIndexedTextureChannels = 99;
        }
        return generatedOK;
    }
};
'''

MATERIALS = r'''
bool emissive;
void add_common_permutations(LLGLSLShader* shader) {
    if (emissive) shader->addPermutation("HAS_EMISSIVE", "1");
}
void make_stochastic_variant(LLGLSLShader& base, bool& stochastic) {
    assert(base.mShaderFiles[1].first == "deferred/materialF.glsl");
    stochastic = true;
}
void materialPass() {
    LLGLSLShader gDeferredMaterialProgram[32];
    bool gDeferredMaterialStochasticProgram[32]{};
    bool success = true, use_sun_shadow = true;
    std::vector<LLGLSLShader*> mShaderList;
    int mShaderLevel[] = {0, 0, 3};
    for (bool enabled : {false, true, false}) {
        emissive = enabled;
        driver.targets["gbuffer_emissive"] = enabled ? 3 : -1;
        for (auto& marker : gDeferredMaterialStochasticProgram) marker = false;
'''

CHECKS = r'''
        for (unsigned i = 0; i < 32; ++i) {
            auto& shader = gDeferredMaterialProgram[i];
            bool blend = (i & 3) == 1;
            std::string expected = blend ? "deferred/materialF.glsl" :
                "slang/gbuffer/legacy" + std::to_string(i % 16) + (enabled ? "_4.glsl" : "_3.glsl");
            assert(shader.attempts.size() == 1 && shader.attempts.front() == expected);
            assert(shader.mShaderFiles.front().first == "deferred/materialV.glsl");
            assert(shader.mDefines.count("HAS_SKIN") == (i >= 16));
            assert(shader.mFeatures.hasObjectSkinning == (i >= 16));
            assert(shader.mDefines.count("HAS_EMISSIVE") == enabled);
            assert(gDeferredMaterialStochasticProgram[i] == blend);
            if (i < 16) assert(shader.mRiggedVariant == &gDeferredMaterialProgram[i + 16]);
            shader.attempts.clear();
        }
    }
}

void exercise(const llgbuffer::Program& surface, std::string name, unsigned maps, bool fourth) {
    LLGLSLShader shader;
    const auto files = shader.mShaderFiles;
    const auto& layout = fourth ? surface.emissive : surface.base;
    assert(layout.maps == maps);
    std::string generated = "slang/gbuffer/" + name + (fourth ? "4.glsl" : "3.glsl");
    assert(layout.fragment == generated);
    if (fourth) shader.addPermutation("HAS_EMISSIVE", "1");
    shader.mFeatures.mIndexedTextureChannels = maps ? 0 : 4;
    driver = Driver{};
    driver.targets["gbuffer_emissive"] = fourth ? 3 : -1;
    auto check = [&](bool admitted, int attempts) {
        // As at reload, the caller provides the original pair before each selection.
        shader.mShaderFiles = files;
        shader.attempts.clear();
        const auto defines = shader.mDefines;
        int indexed = shader.mFeatures.mIndexedTextureChannels;
        assert(loadSurface(shader, surface) == (admitted || shader.originalOK));
        assert(int(shader.attempts.size()) == attempts);
        assert(shader.attempts.front() == (admitted || attempts == 2 ? generated : files[1].first));
        assert(shader.attempts.back() == (admitted ? generated : files[1].first));
        assert(shader.mShaderLevel == 3 && shader.mFeatures.mIndexedTextureChannels == indexed);
        assert(shader.mDefines == defines && shader.mShaderFiles[0] == files[0]);
        assert(shader.mShaderFiles[1].first == shader.attempts.back());
    };
    check(true, 1);
    LLRender::sGLCoreProfile = false; check(false, 1);
    LLRender::sGLCoreProfile = true;
    gGLManager.mGLVersion = 4.5f; check(false, 1);
    gGLManager.mGLVersion = 4.6f;
    for (int channels : {1, 3, 8, maps ? 4 : 0}) {
        shader.mFeatures.mIndexedTextureChannels = channels;
        check(false, 1);
    }
    shader.mFeatures.mIndexedTextureChannels = maps ? 0 : 4;
    shader.dropLevel = true; check(false, 2);
    shader.dropLevel = false;
    shader.generatedOK = false; check(false, 2);
    shader.originalOK = false; check(false, 2);
    shader.originalOK = shader.generatedOK = true;
    shader.mProgramObject = 0; check(false, 2);
    shader.mProgramObject = 17;
    shader.position = 2; check(false, 2);
    shader.position = 0;
    for (auto& target : driver.targets) {
        const int expected = target.second;
        target.second = expected < 0 ? 3 : -1;
        check(false, 2);
        target.second = expected;
    }
    for (const char* param : layout.parameters) {
        if (!param) continue;
        driver.missing = param;
        check(false, 2);
        driver.missing.clear();
    }
    for (int i = 0; i < 4; ++i) {
        if (maps && !(maps & (1u << i))) continue;
        if (maps) shader.missingRole = i;
        else driver.missing = "tex" + std::to_string(i);
        check(false, 2);
        driver.missing.clear();
        shader.missingRole = -1;
        for (int bad : {-1, 4, i == 0 ? 1 : 0}) {
            driver.units[i] = shader.channels[i] = bad;
            check(false, 2);
        }
        driver.units[i] = shader.channels[i] = i;
    }
    if (!maps || (maps & 6) == 6) {
        std::swap(driver.units[1], driver.units[2]);
        check(false, 2);
        std::swap(shader.channels[1], shader.channels[2]);
        check(maps != 0, maps ? 1 : 2);
        std::swap(driver.units[1], driver.units[2]);
        std::swap(shader.channels[1], shader.channels[2]);
    }
    check(true, 1);
}

void worldPair(bool rigged, bool fourth, bool ring) {
    using namespace LLVertexBuffer;
    const std::string original = "deferred/pbropaqueV.glsl";
    const std::string fragment = "deferred/pbropaqueF.glsl";
    const std::string vertex = rigged ? "slang/world/pbrRigged.glsl" : "slang/world/pbrStatic.glsl";
    const auto& layout = fourth ? llgbuffer::pbr.emissive : llgbuffer::pbr.base;
    LLGLSLShader shader;
    shader.mShaderFiles[0].first = original;
    shader.mShaderFiles[1].first = fragment;
    shader.mFeatures.hasObjectSkinning = rigged;
    if (rigged) shader.mDefines["HAS_SKIN"] = "1";
    if (ring) shader.mDefines["LL_POSE_RING_V1"] = "1";
    if (fourth) shader.mDefines["HAS_EMISSIVE"] = "1";
    driver = Driver{};
    driver.targets["gbuffer_emissive"] = fourth ? 3 : -1;
    auto check = [&](bool admitted, unsigned attempts) {
        auto test = shader;
        assert(loadSurface(test, llgbuffer::pbr));
        assert(test.attempts.size() == attempts && test.mDefines == shader.mDefines);
        assert(test.mShaderLevel == 3 && test.mFeatures.mIndexedTextureChannels == 0);
        assert(test.mShaderFiles[0].first == (admitted ? vertex : original));
        assert(test.mShaderFiles[1].first == (test.generatedOK ? layout.fragment : fragment));
        if (attempts > 1) {
            assert(test.vertices.front() == vertex && test.vertices.at(1) == original);
            assert(test.attempts.front() == layout.fragment && test.attempts.at(1) == layout.fragment);
        }
    };
    check(true, 1);
    for (auto input : {TYPE_NORMAL, TYPE_TEXCOORD0, TYPE_COLOR, TYPE_TANGENT, TYPE_WEIGHT4}) {
        shader.missingInput = input;
        const bool valid = !rigged && input == TYPE_WEIGHT4;
        check(valid, valid ? 1 : 2);
    }
    shader.missingInput = -1;
    for (const char* name : {"modelview_matrix", "projection_matrix", "texture_matrix0",
                             "texture_base_color_transform[0]", "texture_normal_transform[0]",
                             "texture_metallic_roughness_transform[0]",
                             rigged ? "matrixPalette[0]" : "normal_matrix"}) {
        driver.missing = name;
        check(false, 2);
    }
    driver.missing = "displayPose";
    check(!ring, ring ? 2 : 1);
    driver.missing = "texture_emissive_transform[0]";
    check(!fourth, fourth ? 2 : 1);
    driver.missing.clear();
    shader.vertexOK = false;
    check(false, 2);
    shader.generatedOK = false;
    check(false, 3);
    shader.generatedOK = shader.vertexOK = true;
    shader.mDefines["IS_HUD"] = "1";
    check(false, 1);
    shader.mDefines.erase("IS_HUD");
    shader.mFeatures.hasObjectSkinning = !rigged;
    check(false, 1);
    driver = Driver{};
}

int main() {
    using namespace llgbuffer;
    materialPass();
    for (bool fourth : {false, true}) {
        worldPair(false, fourth, false);
        worldPair(true, fourth, false);
        worldPair(true, fourth, true);
        exercise(pbr, "pbr", fourth ? 15 : 7, fourth);
        exercise(eyes, "simple0_", 1, fourth);
        exercise(mask, "simple1_", 1, fourth);
        exercise(maskNoColor, "simple2_", 1, fourth);
        exercise(bump, "simple3_", 3, fourth);
        exercise(indexed, "simple4_", 0, fourth);
        exercise(indexedMask, "simple5_", 0, fourth);
        for (int i = 0; i < 16; ++i) {
            if ((i & 3) == 1) {
                assert(!legacy[i].base.fragment && !legacy[i].emissive.fragment);
                continue;
            }
            exercise(legacy[i], "legacy" + std::to_string(i) + "_", 1 | ((i & 8) >> 2) | (i & 4), fourth);
        }
    }
    driver = Driver{};
    LLGLSLShader base, rigged;
    for (int malformed = 0; malformed < 4; ++malformed) {
        LLGLSLShader shader;
        if (malformed == 0) shader.mShaderFiles[0].second = GL_FRAGMENT_SHADER;
        if (malformed == 1) shader.mShaderFiles[1].second = GL_VERTEX_SHADER;
        if (malformed == 2) shader.mShaderFiles.resize(1);
        if (malformed == 3) shader.mShaderFiles.emplace_back("helper.glsl", GL_FRAGMENT_SHADER);
        const auto original = shader.mShaderFiles;
        assert(loadSurface(shader, pbr));
        assert(shader.attempts.size() == 1 && shader.mShaderFiles == original);
    }
    base.mShaderFiles[1].first = "deferred/pbropaqueF.glsl";
    base.mDefines["ORIGINAL"] = "1";
    rigged.generatedOK = false;
    assert(make_rigged_variant(base, rigged, &pbr));
    assert(rigged.attempts.size() == 2 && rigged.mShaderFiles == base.mShaderFiles);
    assert(rigged.mFeatures.hasObjectSkinning && rigged.mDefines.count("HAS_SKIN"));
    assert(!base.mFeatures.hasObjectSkinning && !base.mDefines.count("HAS_SKIN"));
    assert(base.mRiggedVariant == &rigged && rigged.mDefines.count("ORIGINAL"));
    rigged.generatedOK = true;
    assert(make_rigged_variant(base, rigged, &pbr));
    assert(rigged.mShaderFiles[1].first == pbr.base.fragment);
    assert(base.mShaderFiles[1].first == "deferred/pbropaqueF.glsl");
    rigged.attempts.clear();
    assert(make_rigged_variant(base, rigged));
    assert(rigged.attempts.size() == 1 && rigged.mShaderFiles == base.mShaderFiles);
}
'''


class SurfaceLoaderTest(unittest.TestCase):
    def test_surface_selection_and_material_reload(self):
        manager = (VIEWER / 'llviewershadermgr.cpp').read_text(encoding='utf-8-sig')
        start = manager.index('static bool validateSurface(')
        end = manager.index('\n}', manager.index('static bool make_rigged_variant(', start)) + 2
        loop = manager.index('for (U32 i = 0; i < LLMaterial::SHADER_COUNT*2; ++i)',
                             manager.index('gDeferredBumpProgram.mName ='))
        stop = manager.index('gDeferredMaterialProgram[1].mFeatures.hasLighting = true;', loop)
        source = STUBS + manager[start:end] + MATERIALS + manager[loop:stop] + CHECKS
        compiler = shutil.which('clang++') or shutil.which('g++')
        self.assertIsNotNone(compiler)
        TEMP.mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory(dir=TEMP) as directory:
            path = Path(directory) / 'surface.cpp'
            path.write_text(source, encoding='utf-8')
            exe = path.with_suffix('.exe')
            subprocess.run([compiler, '-std=c++17', '-Wall', '-Wextra', '-Werror', '-I', VIEWER, path, '-o', exe],
                           check=True, timeout=120)
            result = subprocess.run([exe], capture_output=True, text=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stderr[-1500:])


if __name__ == '__main__':
    unittest.main()

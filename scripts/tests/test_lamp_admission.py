# SPDX-License-Identifier: GPL-3.0-or-later
"""Force packet-only failures through the live three-program admission sequence."""
import unittest

if __package__:
    from .test_renderer_shadow_lookup import VIEWER, run_fixture
else:
    from test_renderer_shadow_lookup import VIEWER, run_fixture


FIXTURE = r'''
#include <cassert>
#include <set>
#include <string>
#include <sstream>
#include <vector>
#include <utility>
#define LL_INFOS(channel) std::ostringstream()
#define LL_WARNS(channel) std::ostringstream()
#define LL_ENDL ""
#define llassert assert
enum { GL_VERTEX_SHADER, GL_FRAGMENT_SHADER, SHADER_DEFERRED=0, PROXY_LAMP_UTIL, PACKET_LAMP_UTIL };

int failure, attempts;
struct LLGLSLShader
{
    std::string mName;
    struct { bool hasSrgb, isDeferred, hasFullGBuffer, hasShadows; } mFeatures{};
    std::vector<std::pair<std::string,int>> mShaderFiles;
    int mShaderLevel=0, mProgramObject=0;
    std::set<std::string> mDefines;
    void clearPermutations() { mDefines.clear(); }
    void addPermutation(const char* name, const char*) { mDefines.insert(name); }
    bool createShader()
    {
        if (mDefines.count("PACKET_LAMP") && ++attempts==failure) return false;
        return true;
    }
};
bool canLoadLampShaders() { return failure!=-2; }
bool canLoadPacketLamps() { return canLoadLampShaders() && failure!=-1; }
bool use_projector_shadow_pool() { return canLoadLampShaders(); }
void add_common_permutations(LLGLSLShader*) {}
bool attachShaderFeatures(LLGLSLShader* obj) { return !obj->mDefines.count("PACKET_LAMP") || failure!=7; }
int glCreateProgram() { return 1; }
bool validateLamp(const LLGLSLShader&,bool packet) { return !packet || attempts+3!=failure; }

int main()
{
    for (failure=-2;failure<=8;++failure)
    {
        // -2 Legacy, -1 capability, 0 success, 1..3 link, 4..6 validation,
        // 7 helper attachment, 8 missing packet receiver.
        attempts=0;
        bool success=true, sLampShadersReady=false, sPacketLampsReady=false;
        int mShaderLevel[]={3};
        std::set<int> mFragmentShaderObjects{PROXY_LAMP_UTIL};
        if (failure!=8) mFragmentShaderObjects.insert(PACKET_LAMP_UTIL);
        LLGLSLShader gDeferredLightProgram, gDeferredSpotLightProgram, gDeferredMultiSpotLightProgram;
        /* live admission */
        assert(success);
        assert(sLampShadersReady==canLoadLampShaders());
        assert(sPacketLampsReady==(failure==0));
        const auto check=[&](const LLGLSLShader& program,bool spot,bool fullscreen) {
            assert(program.mShaderFiles.size()==2+unsigned(sLampShadersReady));
            assert(bool(program.mDefines.count("sampleProjectorShadow"))==sLampShadersReady);
            if (sLampShadersReady)
            {
                assert(program.mShaderFiles[2].first=="deferred/lampContactF.glsl");
                assert(program.mShaderFiles[2].second==GL_FRAGMENT_SHADER);
            }
            assert(bool(program.mDefines.count("PACKET_LAMP"))==sPacketLampsReady);
            assert(bool(program.mDefines.count("PROXY_LAMP"))==sLampShadersReady);
            assert(bool(program.mDefines.count("MULTI_SPOTLIGHT"))==fullscreen);
            const auto vertex=sPacketLampsReady ? "packetLightV" : fullscreen ? "multiPointLightV" :
                (!spot && sLampShadersReady ? "proxyPointV" : "pointLightV");
            const auto fragment=sPacketLampsReady ? (spot ? "packetSpotF" : "packetPointF") :
                spot ? "spotLightF" : (sLampShadersReady ? "proxyPointF" : "pointLightF");
            assert(program.mShaderFiles[0].first==std::string("deferred/")+vertex+".glsl");
            assert(program.mShaderFiles[1].first==std::string("deferred/")+fragment+".glsl");
        };
        check(gDeferredLightProgram,false,false);
        check(gDeferredSpotLightProgram,true,false);
        check(gDeferredMultiSpotLightProgram,true,true);
    }
}
'''


class LampAdmission(unittest.TestCase):
    def test_packet_failure_preserves_scalar_proxy(self):
        manager = (VIEWER / 'llviewershadermgr.cpp').read_text(encoding='utf-8')
        start = manager.index('    LLGLSLShader lamp_objects;')
        end = manager.index('\n    }', manager.index('success = sLampShadersReady ||', start)) + 6
        run_fixture(FIXTURE.replace('/* live admission */', manager[start:end]))


if __name__ == '__main__':
    unittest.main()

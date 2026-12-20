// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise the two distinct texture ownership models on an actual driver.
#include "alpha_fixture.h"
#include "../gl46/alpha_measure.h"
#include <array>

namespace
{
using namespace render::gl46;
using alpha_fixture::load;

void check(bool valid,const char* message)
{
    if (!valid) throw std::runtime_error(message);
}

void run(Context& gl)
{
    GLuint single{},multi{},cube{},sampler{};
    gl.CreateTextures(GL_TEXTURE_2D,1,&single);
    gl.CreateTextures(GL_TEXTURE_2D_MULTISAMPLE,1,&multi);
    gl.CreateTextures(GL_TEXTURE_CUBE_MAP,1,&cube);
    load<PFNGLCREATESAMPLERSPROC>("glCreateSamplers")(1,&sampler);
    std::array<GLuint,4> incoming{};
    gl.CreateTextures(GL_TEXTURE_2D_MULTISAMPLE,3,incoming.data());
    gl.CreateTextures(GL_TEXTURE_2D,1,&incoming[3]);
    gl.ActiveTexture(GL_TEXTURE7);
    const auto at=[&](GLenum target,GLuint unit) {
        GLint value{};
        gl.GetIntegeri_v(target,unit,&value);
        return GLuint(value);
    };
    const auto active=[&]() {
        GLint value{};
        glGetIntegerv(GL_ACTIVE_TEXTURE,&value);
        check(value==GL_TEXTURE7,"active texture leaked");
    };

    // Negative control. A zero in a multi-bind also unbinds the unrelated
    // cube map. A zero sampler is separate and leaves the textures intact.
    gl.BindTextureUnit(2,cube);
    gl.BindTextureUnit(2,multi);
    gl.BindTextureUnit(2,single);
    gl.BindSampler(2,sampler);
    const GLuint zero{};
    gl.BindTextures(2,1,&zero);
    check(!at(GL_TEXTURE_BINDING_2D,2) && !at(GL_TEXTURE_BINDING_2D_MULTISAMPLE,2) &&
          !at(GL_TEXTURE_BINDING_CUBE_MAP,2) && at(GL_SAMPLER_BINDING,2)==sampler,
          "zero texture did not expose cross-target loss");

    for (unsigned imageMask=0;imageMask<16;++imageMask)
    for (unsigned samplerMask=0;samplerMask<16;++samplerMask)
    {
        for (GLuint i=0;i<4;++i)
        {
            gl.BindTextureUnit(i,0);
            gl.BindTextureUnit(i,cube);
            gl.BindTextureUnit(i,i==3 ? multi : single);
            if (imageMask & (1u<<i)) gl.BindTextureUnit(i,i==3 ? single : multi);
            gl.BindSampler(i,(samplerMask & (1u<<i)) ? sampler : 0);
        }
        const auto inspect=[&](bool borrowed) {
            active();
            for (GLuint i=0;i<4;++i)
            {
                const bool occupied=(imageMask & (1u<<i))!=0;
                const GLuint image=borrowed ? incoming[i] : occupied ? (i==3 ? single : multi) : 0;
                check(at(GL_TEXTURE_BINDING_2D,i)==(i==3 ? image : single),"single-sample target");
                check(at(GL_TEXTURE_BINDING_2D_MULTISAMPLE,i)==(i==3 ? multi : image),"MS target");
                check(at(GL_TEXTURE_BINDING_CUBE_MAP,i)==cube,"foreign cube lost");
                check(at(GL_SAMPLER_BINDING,i)==(!borrowed && (samplerMask & (1u<<i)) ? sampler : 0),
                      "sampler state");
            }
        };
        {
            AlphaInputs scope(gl,incoming);
            inspect(true);
        }
        inspect(false);
        auto invalid=incoming;
        invalid[samplerMask%4]=0;
        try { AlphaInputs scope(gl,invalid); throw std::runtime_error("accepted a missing input"); }
        catch (const std::invalid_argument&) {}
        inspect(false);
    }

    // Owned, dense ranges can span several stack batches. Check tails and
    // the adjacent untouched unit in both directions across a run boundary.
    for (GLuint count:{0u,1u,4u,15u,16u,17u,31u,32u,33u})
    {
        for (GLuint i=0;i<=count;++i)
        {
            gl.BindTextureUnit(i,single);
            gl.BindTextureUnit(i,cube);
            gl.BindSampler(i,sampler);
        }
        SampledUnits batch(gl);
        for (GLuint i=0;i<count;++i) batch.add(incoming[3]);
        batch.flush();
        active();
        for (GLuint i=0;i<=count;++i)
        {
            check(at(GL_TEXTURE_BINDING_2D,i)==(i<count ? incoming[3] : single),"wrong batch boundary");
            check(at(GL_SAMPLER_BINDING,i)==(i<count ? 0 : sampler),"sampler batch boundary");
            check(at(GL_TEXTURE_BINDING_CUBE_MAP,i)==cube,"unrelated target cleared");
        }
    }
    glDeleteTextures(4,incoming.data());
    for (auto texture:{single,multi,cube}) glDeleteTextures(1,&texture);
    load<PFNGLDELETESAMPLERSPROC>("glDeleteSamplers")(1,&sampler);
    check(!gl.errors && glGetError()==GL_NO_ERROR,"driver reported an error");
}
}

int main()
{
    try
    {
        Context gl;
        run(gl);
        std::cout << "PASS 256 borrowed texture/sampler masks, zero-name control, 9 owned ranges\n";
        return 0;
    }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}

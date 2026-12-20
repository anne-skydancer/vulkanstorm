// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../../indra/newview/render_extract/m5_material.h"
#include <iostream>
#include <stdexcept>
#include <vector>

// Match the viewer API without linking the viewer. In particular there
// is a gap between the packed ORM and emission transform uniforms.
class LLShaderMgr
{
public:
    enum
    {
        SPECULAR_COLOR = 1, ENVIRONMENT_INTENSITY, EMISSIVE_BRIGHTNESS,
        MINIMUM_ALPHA = 8, ROUGHNESS_FACTOR, METALLIC_FACTOR, EMISSIVE_COLOR,
        TEXTURE_BASE_COLOR_TRANSFORM = 20, TEXTURE_NORMAL_TRANSFORM,
        TEXTURE_METALLIC_ROUGHNESS_TRANSFORM, TEXTURE_EMISSIVE_TRANSFORM = 24
    };
};

namespace
{
using render::alpha_material::Family;
using render::alpha_material::Packet;
using render_extract::m5_alpha::Material;
void check(bool valid) { if (!valid) throw std::runtime_error("M5 alpha material mismatch"); }

struct Shader
{
    struct Write
    {
        unsigned slot;
        std::vector<float> values;
        bool operator==(const Write& b) const { return slot == b.slot && values == b.values; }
    };
    std::vector<Write> calls;
    void uniform1f(unsigned slot, float x) { calls.push_back({slot,{x}}); }
    void uniform4f(unsigned slot, float r, float g, float b, float a) { calls.push_back({slot,{r,g,b,a}}); }
    void uniform3fv(unsigned slot, unsigned count, const float* p)
    {
        check(count == 1);
        calls.push_back({slot,std::vector<float>(p,p+3)});
    }
    void uniform4fv(unsigned slot, unsigned count, const float* p)
    {
        check(count == 2);
        calls.push_back({slot,std::vector<float>(p,p+8)});
    }
};

struct Transform
{
    Packet::Transform packed;
    void getPacked(float (&out)[8]) const { std::copy(packed.begin(), packed.end(), out); }
};

void legacy()
{
    Shader shader;
    Material basic, material;
    const float white[] = {1,1,1,1};
    float tinted[] = {0.25f,0.5f,0.75f,0.125f};
    check(!basic.packet.complete());
    basic.legacy(shader,false,white,0,1);
    check(basic.packet.complete() && basic.packet.family == Family::basic);
    check(basic.packet.specular == std::array<float,4>{1,1,1,1} &&
          basic.packet.brightness == 1 && basic.packet.environment == 0);
    material.legacy(shader,true,tinted,0.875f,0);
    tinted[3] = 0;
    check(material.packet.complete() && material.packet.family == Family::material);
    check(material.packet.specular == std::array<float,4>{0.25f,0.5f,0.75f,0.125f} &&
          material.packet.brightness == 0 && material.packet.environment == 0.875f);
    check(shader.calls == std::vector<Shader::Write>{
        {1,{1,1,1,1}}, {2,{0}}, {3,{1}},
        {1,{0.25f,0.5f,0.75f,0.125f}}, {2,{0.875f}}, {3,{0}}});
    auto other = material.packet;
    other.specular[3] = 1;
    check(!(other == material.packet));
}

void pbr()
{
    Shader shader;
    Transform base{{1,2,-3,0,4,5,0,0}}, normal{{6,7,8,0,-9,10,0,0}};
    Transform orm{{11,12,13,0,14,-15,0,0}}, emission{{16,17,-18,0,19,20,0,0}};
    float rgb[] = {2,0.25f,4};
    Material row;
    row.pbrMinimum(shader,-1);
    check(!row.packet.complete() && shader.calls.size() == 1);
    row.pbrBase(shader,base);
    check(!row.packet.complete() && shader.calls.size() == 2);
    row.pbrShading(shader,0.75f,0.125f,rgb,normal,orm,emission);
    check(row.packet.complete() && row.packet.family == Family::pbr);
    check(shader.calls == std::vector<Shader::Write>{
        {8,{-1}}, {20,{1,2,-3,0,4,5,0,0}},
        {9,{0.75f}}, {10,{0.125f}}, {11,{2,0.25f,4}},
        {21,{6,7,8,0,-9,10,0,0}}, {22,{11,12,13,0,14,-15,0,0}},
        {24,{16,17,-18,0,19,20,0,0}}});
    Packet expected;
    expected.family = Family::pbr;
    expected.minimumAlpha = -1;
    expected.roughness = 0.75f;
    expected.metallic = 0.125f;
    expected.emissive = {2,0.25f,4};
    expected.transforms = {base.packed,normal.packed,orm.packed,emission.packed};
    rgb[0] = 0;
    emission.packed[5] = 0;
    check(row.packet == expected);
    expected.transforms[3][5] = 0;
    check(!(row.packet == expected));

    Material missing;
    missing.pbrBase(shader,base);
    missing.pbrShading(shader,1,0,rgb,normal,orm,emission);
    check(!missing.packet.complete());
    row.pbrMinimum(shader,-1);
    check(!row.packet.complete());
}
}

int main()
{
    legacy();
    pbr();
    std::cout << "M5 alpha material packet and host uniform order passed\n";
}

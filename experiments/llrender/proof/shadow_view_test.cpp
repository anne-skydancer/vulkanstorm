// SPDX-License-Identifier: GPL-3.0-or-later
// Renderer-free cube lookup checks. Optional argument is a private M1VT v1 angles.bin.
#include "llshadowview.h"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>

namespace
{
void check(bool valid, int line)
{
    if (!valid)
    {
        std::cerr << "Cube lookup failure on line " << line << '\n';
        std::exit(1);
    }
}
#define REQUIRE(test) check((test), __LINE__)

using glm::vec3;
using glm::vec4;
using glm::mat4;
using glm::dvec4;
using glm::dmat4;

const mat4 rotatedLamp = glm::rotate(mat4(1), 1.17f, glm::normalize(vec3(1,-2,3)));

// Same major-axis convention as stCubeFacePick. Probe both sides of each
// seam. An exact tie may legitimately round to either adjacent face.
int face(vec3 p)
{
    const auto a = glm::abs(p);
    if (a.z >= a.x && a.z >= a.y) return p.z <= 0 ? 0 : 5;
    if (a.x >= a.y) return p.x >= 0 ? 1 : 2;
    return p.y >= 0 ? 3 : 4;
}

struct Results
{
    unsigned pairs = 0, rays = 0;
    double worst = 0, previous = 0;

    void test(const mat4& camera, const mat4& lamp)
    {
        const auto lookup = llshadowview::relative(camera, lamp);
        // The reference uses the exact input floats, including the rounded
        // translation used for the draw. Compose the full affine matrices.
        const dmat4 toEye = dmat4(camera) * dmat4(lamp);
        const dmat4 identity = dmat4(lookup.fromEye) * toEye;
        for (int j=0; j<4; ++j)
            REQUIRE(glm::length(identity[j]-dmat4(1)[j]) < (j==3 ? 2e-6 : 2e-7));
        REQUIRE(glm::length(lookup.originEye-vec3(toEye[3])) < 1e-6f);
        REQUIRE(glm::length(lookup.fromEye*vec4(lookup.originEye,1)-vec4(0,0,0,1)) < 3e-6f);

        const mat4 old = glm::inverse(lamp) * glm::inverse(camera);
        ++pairs;
        auto ray = [&](const vec3& local) {
            // Round once at the simulated G-buffer / shader boundary.
            const vec4 eye(toEye * dvec4(local,1));
            const vec4 expected(local,1);
            const vec4 actual = lookup.fromEye * eye;
            const double error = glm::length(actual-expected);
            REQUIRE(error < 4e-6 && face(vec3(actual))==face(local));
            worst = std::max(worst,error);
            previous = std::max(previous,double(glm::length(old*eye-expected)));
            ++rays;
        };
        for (int axis=0; axis<3; ++axis)
        for (float sign : {-1.f,1.f})
        {
            vec3 p(0);
            p[axis] = sign*4.f;
            ray(p);
            // At 4 m each of the 12 edges and 8 corners is approached
            // from every incident face, with a 64 micrometre margin.
            for (float u : {-1.f,0.f,1.f})
            for (float v : {-1.f,0.f,1.f})
            {
                if (!u && !v) continue;
                p[(axis+1)%3] = u*(4.f-.000064f);
                p[(axis+2)%3] = v*(4.f-.000064f);
                ray(p);
            }
        }
    }
};

void synthetic(Results& results)
{
    const auto turn = glm::rotate(mat4(1), -.73f, glm::normalize(vec3(3,5,-2)));
    const auto mirror = glm::scale(turn, vec3(-1,1,1));
    for (float altitude : {0.f,3576.234f,4095.875f})
    for (const mat4& basis : {mat4(1),turn,mirror})
    for (const mat4& lampAxes : {mat4(1),rotatedLamp})
    for (const vec3& shift : {vec3(0),vec3(-256,512,0)})
    {
        const vec3 eye = vec3(130.125f,89.625f,altitude) + shift;
        const vec3 bulb = eye + vec3(2.375f,-1.25f,3.75f);
        mat4 view = glm::translate(basis,-eye);
        const mat4 lamp = glm::translate(mat4(1),bulb)*lampAxes;
        results.test(view,lamp);
        // A render view can diverge from the nominal camera, even at
        // the same orientation. The supplied translation is authoritative.
        view[3].z = std::nextafter(view[3].z, view[3].z+1.f);
        results.test(view,lamp);
    }
    REQUIRE(results.previous > .0001); // The high-altitude controls expose the old cancellation.
}

// Read the modelview emitted by render_extract/tilt.h. Place synthetic
// lights near the recorded eye and retain only aggregate errors.
unsigned recorded(Results& results, const char* path)
{
    std::ifstream input(path,std::ios::binary);
    std::array<unsigned char,944> row{};
    const auto word = [&](int i) {
        uint32_t value = 0;
        for (int j=0; j<4; ++j) value |= uint32_t(row[i+j]) << (8*j);
        return value;
    };
    const auto real = [&](int i) { return std::bit_cast<float>(word(i)); };
    REQUIRE(input.read(reinterpret_cast<char*>(row.data()),12).good());
    const auto count = word(8);
    REQUIRE(word(0)==0x5456314du && word(4)==1 && count>0 && count<=32768);
    unsigned views = 0;
    for (unsigned i=0; i<count; ++i)
    {
        REQUIRE(input.read(reinterpret_cast<char*>(row.data()),row.size()).good());
        if (word(812)!=3) continue; // Only frames with the local shadow pool.
        mat4 view(1);
        for (int j=0; j<16; ++j) view[j/4][j%4] = real(676+4*j);
        const vec3 eye(real(56),real(60),real(64));
        const mat4 lamp = glm::translate(mat4(1),eye+vec3(2.375f,-1.25f,3.75f));
        results.test(view,lamp);
        results.test(view,lamp*rotatedLamp);
        ++views;
    }
    REQUIRE(views && input.peek()==std::char_traits<char>::eof());
    return views;
}
}

int main(int argc, char** argv)
{
    REQUIRE(argc==1 || argc==2);
    Results results;
    synthetic(results);
    const unsigned views = argc==2 ? recorded(results,argv[1]) : 0;
    std::cout << views << " recorded views, " << results.pairs << " view/lamp pairs, "
              << results.rays << " cube rays. Maximum local error in mm "
              << results.worst*1000 << " (previous " << results.previous*1000 << ")\n";
}

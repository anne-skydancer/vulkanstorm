// SPDX-License-Identifier: GPL-3.0-or-later
#include "llshadowview.h"
#include <glm/gtc/matrix_transform.hpp>
#include <cmath>
#include <iomanip>
#include <iostream>

static void emit(const glm::mat4& m)
{
    for (int c=0; c<4; ++c)
        for (int r=0; r<4; ++r) std::cout << ' ' << m[c][r];
}

int main()
{
    std::cout << std::setprecision(9);
    float altitude, distance, nearZ, farZ, tanHalf;
    int cube, width;
    while (std::cin >> altitude >> distance >> nearZ >> farZ >> tanHalf >> cube >> width)
    {
        const glm::vec3 floor(120,162,altitude);
        const auto lamp = glm::translate(glm::mat4(1), floor + glm::vec3(0,0,distance));
        const auto view = glm::inverse(lamp);
        const float span = nearZ * (float(width)/(width-32));
        const auto proj = cube ? glm::frustum(-span,span,-span,span,nearZ,farZ) :
                                 glm::perspective(2.f*std::atan(tanHalf),1.f,nearZ,farZ);
        for (int i=0; i<180; ++i)
        {
            const double a = 6.28318530718*i/180.;
            const glm::vec3 eye = floor+glm::vec3(2.37*std::cos(a),2.37*std::sin(a),2.35);
            const auto cam = glm::lookAt(eye,floor,glm::vec3(0,0,1));
            const auto before = llshadowview::forTile(cam,lamp,cube ? nullptr : &proj,false);
            const auto after = llshadowview::forTile(cam,lamp,cube ? nullptr : &proj,true);
            // Direct receiver positions in the actual camera's coordinate system.
            const auto receiver = glm::mat4(glm::dmat4(cam) * glm::translate(glm::dmat4(1),glm::dvec3(floor)));
            std::cout << i;
            emit(receiver);
            emit(before.fromEye);
            emit(after.fromEye);
            emit(proj*view);
            emit(proj);
            emit(view);
            for (int j=0; j<3; ++j) std::cout << ' ' << before.originEye[j];
            for (int j=0; j<3; ++j) std::cout << ' ' << after.originEye[j];
            std::cout << '\n';
        }
    }
}

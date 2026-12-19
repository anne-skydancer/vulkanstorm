// SPDX-License-Identifier: GPL-3.0-or-later
// Emit GLM eye-to-light matrices for a controlled orbit of a horizontal floor.
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <cmath>
#include <iostream>
#include <iomanip>
#include <initializer_list>
void print(const glm::mat4& m) {
    for (int c=0;c<4;c++) for (int r=0;r<4;r++) std::cout << ' ' << m[c][r];
}
int main() {
    std::cout << std::setprecision(9);
    for (float height : {0.f, 3576.f}) {
        const glm::vec3 floor(120,162,height), lamp=floor+glm::vec3(0,0,4);
        const auto lamp_view=glm::inverse(glm::translate(glm::mat4(1.f),lamp));
        for (int i=0;i<360;++i) {
            double a=6.28318530718*i/360.;
            const glm::vec3 eye=floor+glm::vec3(2.37*cos(a),2.37*sin(a),2.35);
            const auto cam=glm::lookAt(eye,floor,glm::vec3(0,0,1));
            const glm::mat3 R(cam);
            glm::mat4 floor_to_eye(R);
            floor_to_eye[3]=glm::vec4(R*(floor-eye),1);
            // llprojectorshadows.cpp, bind the camera-relative light centre and cube matrix.
            auto from_view=lamp_view*glm::inverse(cam);
            auto centre=cam*glm::vec4(lamp,1);
            glm::mat4 control(glm::transpose(R));
            control[3]=glm::vec4(eye-lamp,1);
            const auto local=R*(lamp-eye);
            std::cout << height << ' ' << i;
            print(floor_to_eye);
            print(from_view);
            print(control);
            std::cout << ' ' << centre.x << ' ' << centre.y << ' ' << centre.z
                      << ' ' << local.x << ' ' << local.y << ' ' << local.z << '\n';
        }
    }
}

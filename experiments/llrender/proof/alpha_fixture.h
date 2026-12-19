// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../gl46/context_win32.h"
#include <fstream>
#include <iterator>

namespace alpha_fixture
{
using render::gl46::Context;
template<class T> T load(const char* name)
{
    auto proc=wglGetProcAddress(name);
    auto v=reinterpret_cast<std::intptr_t>(proc);
    if (v >= -1 && v <= 3) throw std::runtime_error(name);
    return reinterpret_cast<T>(proc);
}

inline GLuint link(Context& gl, const char* vs, const char* fs)
{
    GLuint program=gl.CreateProgram();
    const auto attach=[&](GLenum type,const char* path) {
        std::ifstream file(path);
        if (!file.good()) throw std::runtime_error(path);
        std::string source(std::istreambuf_iterator<char>(file),{});
        const char* p=source.c_str();
        GLuint shader=gl.CreateShader(type);
        gl.ShaderSource(shader,1,&p,nullptr);
        gl.CompileShader(shader);
        GLint ok{};
        gl.GetShaderiv(shader,GL_COMPILE_STATUS,&ok);
        if (!ok) {
            char log[4096]{};
            gl.GetShaderInfoLog(shader,sizeof(log),nullptr,log);
            throw std::runtime_error(log);
        }
        gl.AttachShader(program,shader);
        gl.DeleteShader(shader);
    };
    attach(GL_VERTEX_SHADER,vs);
    attach(GL_FRAGMENT_SHADER,fs);
    gl.LinkProgram(program);
    GLint ok{};
    gl.GetProgramiv(program,GL_LINK_STATUS,&ok);
    if (!ok) {
        char log[4096]{};
        gl.GetProgramInfoLog(program,sizeof(log),nullptr,log);
        throw std::runtime_error(log);
    }
    return program;
}
}

// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../gl46/context_win32.h"
#include <fstream>
#include <sstream>

// Compatibility facade for the original point and floor probes.
inline void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

struct Device : render::gl46::Context
{
    Device() {
        std::cout << glGetString(GL_RENDERER) << '\n' << glGetString(GL_VERSION) << '\n';
    }
    GLuint link(std::initializer_list<std::pair<GLenum,const char*>> shaders, const char* position = nullptr) {
        GLuint prog = CreateProgram();
        if (position) BindAttribLocation(prog,0,position);
        GLint ok = 0;
        char log[8192]{};
        for (auto [stage, name] : shaders) {
            std::ifstream in(name);
            require(bool(in), name);
            std::ostringstream text;
            text << in.rdbuf();
            const auto code = text.str();
            const char* source = code.c_str();
            auto shader = CreateShader(stage);
            ShaderSource(shader, 1, &source, nullptr);
            CompileShader(shader);
            GetShaderiv(shader, GL_COMPILE_STATUS, &ok);
            if (!ok) {
                GetShaderInfoLog(shader,sizeof log,nullptr,log);
                throw std::runtime_error(std::string(name)+" "+log);
            }
            AttachShader(prog,shader);
            DeleteShader(shader);
        }
        LinkProgram(prog);
        GetProgramiv(prog,GL_LINK_STATUS,&ok);
        if (!ok) {
            GetProgramInfoLog(prog,sizeof log,nullptr,log);
            throw std::runtime_error(log);
        }
        return prog;
    }
    void wait() {
        auto fence = FenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE,0);
        require(fence != nullptr, "fence creation");
        const auto status = ClientWaitSync(fence,GL_SYNC_FLUSH_COMMANDS_BIT,10'000'000'000ULL);
        DeleteSync(fence);
        require(status == GL_ALREADY_SIGNALED || status == GL_CONDITION_SATISFIED,"fence timeout/failure");
    }
};

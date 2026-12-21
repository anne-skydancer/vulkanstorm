// SPDX-License-Identifier: GPL-3.0-or-later
// Hidden SDL desktop context for the same GL tests as Windows. Do not
// request a version override or accept a lower profile as a passing test.
#pragma once
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>
#include <SDL2/SDL.h>
#include <iostream>
#include <stdexcept>

namespace render::gl46
{
struct Context
{
    SDL_Window* window{};
    SDL_GLContext context{};
    unsigned errors{};

    static void APIENTRY debug(GLenum, GLenum type, GLuint, GLenum severity, GLsizei,
                               const GLchar* message, const void* opaque)
    {
        if (type != GL_DEBUG_TYPE_ERROR && severity != GL_DEBUG_SEVERITY_HIGH) return;
        auto* self = static_cast<Context*>(const_cast<void*>(opaque));
        ++self->errors;
        std::cerr << message << '\n';
    }

    Context()
    {
        if (SDL_Init(SDL_INIT_VIDEO)) throw std::runtime_error(SDL_GetError());
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 6);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_DEBUG_FLAG);
        window = SDL_CreateWindow("GL test", 0, 0, 64, 64, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
        if (window) context = SDL_GL_CreateContext(window);
        if (!context) throw std::runtime_error(SDL_GetError());
        GLint major{}, minor{}, profile{}, flags{};
        glGetIntegerv(GL_MAJOR_VERSION, &major);
        glGetIntegerv(GL_MINOR_VERSION, &minor);
        glGetIntegerv(GL_CONTEXT_PROFILE_MASK, &profile);
        glGetIntegerv(GL_CONTEXT_FLAGS, &flags);
        if (major < 4 || (major == 4 && minor < 6) || profile != GL_CONTEXT_CORE_PROFILE_BIT ||
            !(flags & GL_CONTEXT_FLAG_DEBUG_BIT)) throw std::runtime_error("Need GL 4.6 core debug");
        glEnable(GL_DEBUG_OUTPUT);
        glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
        glDebugMessageCallback(debug, this);
    }
    ~Context()
    {
        SDL_GL_DeleteContext(context);
        SDL_DestroyWindow(window);
        SDL_Quit();
    }
    Context(const Context&) = delete;
    Context& operator=(const Context&) = delete;
};
}

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
//
// MEASURING BRANCH ONLY, never merged: per-frame counts of OpenGL calls and of the
// viewer's own work, one CSV row a frame when VKSTORM_MEASURE_CSV names a file.
// Only the thread that draws the frame is counted (thread_local).
#pragma once
#include <chrono>

namespace LLMeasure
{
    enum Count : int
    {
        DRAW_SINGLE, DRAW_MULTI, DRAW_MULTI_CMDS, IMMEDIATE, VB_BIND, IB_BIND, PROGRAM, PROGRAM_NO_DRAW,
        UNI_MATRIX, UNI_ARRAY, UNI_SCALAR, STATE_QUERY, PBR_DRAW, SKIN_LOOKUP, SKIN_UPLOAD,
        GROUP_GEOM, GROUP_MESH, PIN, UNPIN, IMPOSTOR, LIGHT_LIST, OBJECT_NEW, POINT_REPAIR, COUNTS
    };
    inline constexpr const char* COUNT_NAMES = "draw_single,draw_multi,draw_multi_cmds,immediate,vb_bind,ib_bind,program,program_no_draw,"
        "uni_matrix,uni_array,uni_scalar,state_query,pbr_draw,skin_lookup,skin_upload,"
        "group_geom,group_mesh,pin,unpin,impostor,light_list,object_new,point_repair";
    // the view being searched, sorted or drawn
    enum View : int { VIEW_MAIN, VIEW_SUN, VIEW_LAMP, VIEW_SPOT, VIEW_PROBE, VIEW_IMPOSTOR, VIEW_WATER, VIEWS };
    inline constexpr const char* VIEW_NAMES[VIEWS] = { "main", "sun", "lamp", "spot", "probe", "impostor", "water" };

    struct Frame
    {
        unsigned n[COUNTS];
        unsigned shadows[VIEWS];
        double   cull[VIEWS], sort[VIEWS], shadow[VIEWS]; // ms; shadow = the whole renderShadow, search and sort included
        unsigned draws_at_program;
        int      shadow_view; // -1 outside renderShadow
    };
    inline thread_local constinit Frame f{ {}, {}, {}, {}, {}, 0, -1 };

    inline void hit(Count c, unsigned by = 1) { f.n[c] += by; }
    inline void program()
    {
        const unsigned draws = f.n[DRAW_SINGLE] + f.n[DRAW_MULTI];
        if (f.n[PROGRAM] && draws == f.draws_at_program) ++f.n[PROGRAM_NO_DRAW];
        f.draws_at_program = draws;
        ++f.n[PROGRAM];
    }
    struct Timer // adds its lifetime to a millisecond total
    {
        explicit Timer(double& total) : t(total), start(std::chrono::steady_clock::now()) {}
        ~Timer() { t += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(); }
        Timer(const Timer&) = delete;
        double& t;
        std::chrono::steady_clock::time_point start;
    };
    struct ShadowView
    {
        explicit ShadowView(View v) : timer(f.shadow[v]) { ++f.shadows[v]; f.shadow_view = v; }
        ~ShadowView() { f.shadow_view = -1; }
        Timer timer;
    };
}

// The calls themselves. A function-like macro is not expanded again inside itself, and a declaration
// ("extern PFN... glUniform1i;") has no parenthesis after the name, so neither is touched.
#define glUseProgram(...) (LLMeasure::program(), glUseProgram(__VA_ARGS__))
#define glDrawRangeElements(...) (LLMeasure::hit(LLMeasure::DRAW_SINGLE), glDrawRangeElements(__VA_ARGS__))
#define glDrawArrays(...) (LLMeasure::hit(LLMeasure::DRAW_SINGLE), glDrawArrays(__VA_ARGS__))
#define glMultiDrawElementsIndirect(...) (LLMeasure::hit(LLMeasure::DRAW_MULTI), glMultiDrawElementsIndirect(__VA_ARGS__))
#define glBindVertexBuffers(...) (LLMeasure::hit(LLMeasure::VB_BIND), glBindVertexBuffers(__VA_ARGS__))
#define LLM_Q(call) (LLMeasure::hit(LLMeasure::STATE_QUERY), call)
#define glGetIntegerv(...) LLM_Q(glGetIntegerv(__VA_ARGS__))
#define glGetFloatv(...) LLM_Q(glGetFloatv(__VA_ARGS__))
#define glGetBooleanv(...) LLM_Q(glGetBooleanv(__VA_ARGS__))
#define glIsEnabled(...) LLM_Q(glIsEnabled(__VA_ARGS__))
#define glGetUniformLocation(...) LLM_Q(glGetUniformLocation(__VA_ARGS__))
#define LLM_U(kind, call) (LLMeasure::hit(LLMeasure::kind), call)
#define glUniform1f(...) LLM_U(UNI_SCALAR, glUniform1f(__VA_ARGS__))
#define glUniform2f(...) LLM_U(UNI_SCALAR, glUniform2f(__VA_ARGS__))
#define glUniform3f(...) LLM_U(UNI_SCALAR, glUniform3f(__VA_ARGS__))
#define glUniform4f(...) LLM_U(UNI_SCALAR, glUniform4f(__VA_ARGS__))
#define glUniform1i(...) LLM_U(UNI_SCALAR, glUniform1i(__VA_ARGS__))
#define glUniform2i(...) LLM_U(UNI_SCALAR, glUniform2i(__VA_ARGS__))
#define glUniform4i(...) LLM_U(UNI_SCALAR, glUniform4i(__VA_ARGS__))
#define glUniform1ui(...) LLM_U(UNI_SCALAR, glUniform1ui(__VA_ARGS__))
#define glUniform1fv(...) LLM_U(UNI_ARRAY, glUniform1fv(__VA_ARGS__))
#define glUniform2fv(...) LLM_U(UNI_ARRAY, glUniform2fv(__VA_ARGS__))
#define glUniform3fv(...) LLM_U(UNI_ARRAY, glUniform3fv(__VA_ARGS__))
#define glUniform4fv(...) LLM_U(UNI_ARRAY, glUniform4fv(__VA_ARGS__))
#define glUniform1iv(...) LLM_U(UNI_ARRAY, glUniform1iv(__VA_ARGS__))
#define glUniform4iv(...) LLM_U(UNI_ARRAY, glUniform4iv(__VA_ARGS__))
#define glUniform4uiv(...) LLM_U(UNI_ARRAY, glUniform4uiv(__VA_ARGS__))
#define glUniformMatrix2fv(...) LLM_U(UNI_MATRIX, glUniformMatrix2fv(__VA_ARGS__))
#define glUniformMatrix3fv(...) LLM_U(UNI_MATRIX, glUniformMatrix3fv(__VA_ARGS__))
#define glUniformMatrix4fv(...) LLM_U(UNI_MATRIX, glUniformMatrix4fv(__VA_ARGS__))
#define glUniformMatrix3x4fv(...) LLM_U(UNI_MATRIX, glUniformMatrix3x4fv(__VA_ARGS__))

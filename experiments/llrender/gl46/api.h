// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Include platform and Khronos GL headers first. Dispatch belongs to a
// single current context and is reloaded on each device creation.
#include <cstdint>
#include <stdexcept>
#include <string>

namespace render::gl46
{
#define GL46_PROCS(X) \
 X(ACTIVETEXTURE, ActiveTexture) \
 X(CREATEBUFFERS, CreateBuffers) X(NAMEDBUFFERSTORAGE, NamedBufferStorage) \
 X(COPYNAMEDBUFFERSUBDATA, CopyNamedBufferSubData) X(BINDBUFFERSBASE, BindBuffersBase) \
 X(GETNAMEDBUFFERSUBDATA, GetNamedBufferSubData) X(BINDBUFFERBASE, BindBufferBase) \
 X(BINDBUFFER, BindBuffer) X(DELETEBUFFERS, DeleteBuffers) \
 X(CREATEVERTEXARRAYS, CreateVertexArrays) X(DELETEVERTEXARRAYS, DeleteVertexArrays) \
 X(VERTEXARRAYVERTEXBUFFERS, VertexArrayVertexBuffers) X(GETNAMEDBUFFERPARAMETERIV, GetNamedBufferParameteriv) \
 X(BINDVERTEXARRAY, BindVertexArray) X(VERTEXARRAYVERTEXBUFFER, VertexArrayVertexBuffer) \
 X(VERTEXARRAYATTRIBBINDING, VertexArrayAttribBinding) X(VERTEXARRAYBINDINGDIVISOR, VertexArrayBindingDivisor) \
 X(VERTEXARRAYATTRIBIFORMAT, VertexArrayAttribIFormat) X(VERTEXARRAYATTRIBFORMAT, VertexArrayAttribFormat) \
 X(ENABLEVERTEXARRAYATTRIB, EnableVertexArrayAttrib) X(VERTEXARRAYELEMENTBUFFER, VertexArrayElementBuffer) \
 X(CREATETEXTURES, CreateTextures) X(TEXTURESTORAGE3D, TextureStorage3D) \
 X(TEXTUREPARAMETERI, TextureParameteri) X(BINDTEXTUREUNIT, BindTextureUnit) X(GETTEXTUREIMAGE, GetTextureImage) \
 X(BINDTEXTURES, BindTextures) X(BINDSAMPLERS, BindSamplers) \
 X(CREATEFRAMEBUFFERS, CreateFramebuffers) X(DELETEFRAMEBUFFERS, DeleteFramebuffers) \
 X(BINDFRAMEBUFFER, BindFramebuffer) X(NAMEDFRAMEBUFFERTEXTURELAYER, NamedFramebufferTextureLayer) \
 X(CHECKNAMEDFRAMEBUFFERSTATUS, CheckNamedFramebufferStatus) X(NAMEDFRAMEBUFFERDRAWBUFFER, NamedFramebufferDrawBuffer) \
 X(NAMEDFRAMEBUFFERREADBUFFER, NamedFramebufferReadBuffer) X(CLIPCONTROL, ClipControl) \
 X(NAMEDFRAMEBUFFERDRAWBUFFERS, NamedFramebufferDrawBuffers) \
 X(CREATEPROGRAM, CreateProgram) X(CREATESHADER, CreateShader) X(SHADERSOURCE, ShaderSource) \
 X(BINDATTRIBLOCATION, BindAttribLocation) X(GETUNIFORMLOCATION, GetUniformLocation) \
 X(GETUNIFORMIV, GetUniformiv) \
 X(BLENDEQUATION, BlendEquation) \
 X(PROGRAMUNIFORMMATRIX4FV, ProgramUniformMatrix4fv) X(PROGRAMUNIFORMMATRIX3X4FV, ProgramUniformMatrix3x4fv) \
 X(COMPILESHADER, CompileShader) X(GETSHADERIV, GetShaderiv) X(GETSHADERINFOLOG, GetShaderInfoLog) \
 X(ATTACHSHADER, AttachShader) X(LINKPROGRAM, LinkProgram) X(GETPROGRAMIV, GetProgramiv) \
 X(GETPROGRAMINFOLOG, GetProgramInfoLog) X(USEPROGRAM, UseProgram) X(DELETESHADER, DeleteShader) \
 X(DELETEPROGRAM, DeleteProgram) X(MEMORYBARRIER, MemoryBarrier) X(DISPATCHCOMPUTE, DispatchCompute) \
 X(DRAWELEMENTSBASEVERTEX, DrawElementsBaseVertex) \
 X(DRAWELEMENTSINDIRECT, DrawElementsIndirect) X(MULTIDRAWELEMENTSINDIRECT, MultiDrawElementsIndirect) \
 X(GENQUERIES, GenQueries) \
 X(QUERYCOUNTER, QueryCounter) X(GETQUERYOBJECTUI64V, GetQueryObjectui64v) X(DELETEQUERIES, DeleteQueries) \
 X(DEBUGMESSAGECALLBACK, DebugMessageCallback) X(FENCESYNC, FenceSync) \
 X(CLIENTWAITSYNC, ClientWaitSync) X(DELETESYNC, DeleteSync) \
 X(TEXTURESTORAGE2D, TextureStorage2D) X(TEXTURESUBIMAGE2D, TextureSubImage2D) \
 X(NAMEDFRAMEBUFFERTEXTURE, NamedFramebufferTexture) X(CLEARNAMEDFRAMEBUFFERFV, ClearNamedFramebufferfv) \
 X(MAPNAMEDBUFFERRANGE, MapNamedBufferRange) X(FLUSHMAPPEDNAMEDBUFFERRANGE, FlushMappedNamedBufferRange) \
 X(UNMAPNAMEDBUFFER, UnmapNamedBuffer) X(BINDBUFFERRANGE, BindBufferRange) \
 X(PROGRAMUNIFORM1F, ProgramUniform1f) X(PROGRAMUNIFORM1I, ProgramUniform1i) \
 X(PROGRAMUNIFORM2FV, ProgramUniform2fv) X(PROGRAMUNIFORM3FV, ProgramUniform3fv) \
 X(PROGRAMUNIFORM4FV, ProgramUniform4fv) X(GETACTIVEUNIFORM, GetActiveUniform) \
 X(GETINTERNALFORMATIV, GetInternalformativ) X(BINDSAMPLER, BindSampler) \
 X(GETPROGRAMRESOURCEINDEX, GetProgramResourceIndex) X(GETPROGRAMRESOURCEIV, GetProgramResourceiv) \
 X(GETINTEGER64V, GetInteger64v) X(GETINTEGERI_V, GetIntegeri_v) X(GETGRAPHICSRESETSTATUS, GetGraphicsResetStatus)

struct Api
{
#define DECL(type, func) PFNGL##type##PROC func = nullptr;
    GL46_PROCS(DECL)
#undef DECL
    template<class Loader> void load(Loader lookup)
    {
#define LOAD(type, func) func = reinterpret_cast<PFNGL##type##PROC>(lookup("gl" #func)); \
        if (!func) throw std::runtime_error("unavailable gl" #func);
        GL46_PROCS(LOAD)
#undef LOAD
    }
};
#undef GL46_PROCS
} // namespace render::gl46

// SPDX-License-Identifier: GPL-3.0-or-later
// Real viewer upload, dirty regions, revision tracking and setBuffer.
// Runs the production pool, upload, VAO and indexed draw methods in a private context.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <GL/wglext.h>
#include <cstdint>
#include <iostream>
#include <thread>
#include <stdexcept>
#include <string>
#include <vector>

namespace render::gl46
{
// Owned offscreen surface. No sharing, presentation or viewer dependency.
class Context
{
public:
    PFNGLGETFRAMEBUFFERATTACHMENTPARAMETERIVPROC GetFramebufferAttachmentParameteriv = nullptr;
    PFNGLGETGRAPHICSRESETSTATUSPROC GetGraphicsResetStatus = nullptr;
    PFNGLNAMEDFRAMEBUFFERDRAWBUFFERSPROC NamedFramebufferDrawBuffers = nullptr;
    PFNGLCLIENTWAITSYNCPROC ClientWaitSync = nullptr;
    PFNGLDELETESYNCPROC DeleteSync = nullptr;
    PFNGLFENCESYNCPROC FenceSync = nullptr;
    PFNGLGETNAMEDBUFFERPARAMETERI64VPROC GetNamedBufferParameteri64v = nullptr;
    PFNGLMAPNAMEDBUFFERRANGEPROC MapNamedBufferRange = nullptr;
    PFNGLDRAWELEMENTSBASEVERTEXPROC DrawElementsBaseVertex = nullptr;
    PFNGLMULTIDRAWELEMENTSINDIRECTPROC MultiDrawElementsIndirect = nullptr;
    PFNGLPRIMITIVERESTARTINDEXPROC PrimitiveRestartIndex = nullptr;
    PFNGLATTACHSHADERPROC AttachShader = nullptr;
    PFNGLBINDBUFFERPROC BindBuffer = nullptr;
    PFNGLBINDFRAMEBUFFERPROC BindFramebuffer = nullptr;
    PFNGLBLITNAMEDFRAMEBUFFERPROC BlitNamedFramebuffer = nullptr;
    PFNGLENABLEIPROC Enablei = nullptr;
    PFNGLDISABLEIPROC Disablei = nullptr;
    PFNGLBINDVERTEXARRAYPROC BindVertexArray = nullptr;
    PFNGLCHECKNAMEDFRAMEBUFFERSTATUSPROC CheckNamedFramebufferStatus = nullptr;
    PFNGLCOMPILESHADERPROC CompileShader = nullptr;
    PFNGLCREATEBUFFERSPROC CreateBuffers = nullptr;
    PFNGLCREATEFRAMEBUFFERSPROC CreateFramebuffers = nullptr;
    PFNGLCREATEPROGRAMPROC CreateProgram = nullptr;
    PFNGLCREATESHADERPROC CreateShader = nullptr;
    PFNGLCREATETEXTURESPROC CreateTextures = nullptr;
    PFNGLCREATEVERTEXARRAYSPROC CreateVertexArrays = nullptr;
    PFNGLDEBUGMESSAGECALLBACKPROC DebugMessageCallback = nullptr;
    PFNGLDELETEBUFFERSPROC DeleteBuffers = nullptr;
    PFNGLDELETEFRAMEBUFFERSPROC DeleteFramebuffers = nullptr;
    PFNGLDELETEPROGRAMPROC DeleteProgram = nullptr;
    PFNGLDELETESHADERPROC DeleteShader = nullptr;
    PFNGLDELETEVERTEXARRAYSPROC DeleteVertexArrays = nullptr;
    PFNGLDISABLEVERTEXATTRIBARRAYPROC DisableVertexAttribArray = nullptr;
    PFNGLENABLEVERTEXARRAYATTRIBPROC EnableVertexArrayAttrib = nullptr;
    PFNGLENABLEVERTEXATTRIBARRAYPROC EnableVertexAttribArray = nullptr;
    PFNGLGETINTEGERI_VPROC GetIntegeri_v = nullptr;
    PFNGLGETINTEGER64I_VPROC GetInteger64i_v = nullptr;
    PFNGLBINDBUFFERSBASEPROC BindBuffersBase = nullptr;
    PFNGLBINDBUFFERSRANGEPROC BindBuffersRange = nullptr;
    PFNGLPROGRAMUNIFORM1IPROC ProgramUniform1i = nullptr;
    PFNGLGETNAMEDBUFFERPARAMETERIVPROC GetNamedBufferParameteriv = nullptr;
    PFNGLGETNAMEDBUFFERSUBDATAPROC GetNamedBufferSubData = nullptr;
    PFNGLGETPROGRAMIVPROC GetProgramiv = nullptr;
    PFNGLGETSHADERIVPROC GetShaderiv = nullptr;
    PFNGLGETVERTEXARRAYINDEXEDIVPROC GetVertexArrayIndexediv = nullptr;
    PFNGLGETVERTEXARRAYIVPROC GetVertexArrayiv = nullptr;
    PFNGLLINKPROGRAMPROC LinkProgram = nullptr;
    PFNGLNAMEDBUFFERSTORAGEPROC NamedBufferStorage = nullptr;
    PFNGLNAMEDFRAMEBUFFERTEXTUREPROC NamedFramebufferTexture = nullptr;
    PFNGLSHADERSOURCEPROC ShaderSource = nullptr;
    PFNGLTEXTURESTORAGE2DPROC TextureStorage2D = nullptr;
    PFNGLTEXTUREPARAMETERIPROC TextureParameteri = nullptr;
    PFNGLGETTEXTUREPARAMETERIVPROC GetTextureParameteriv = nullptr;
    PFNGLGETTEXTURELEVELPARAMETERIVPROC GetTextureLevelParameteriv = nullptr;
    PFNGLISFRAMEBUFFERPROC IsFramebuffer = nullptr;
    PFNGLUSEPROGRAMPROC UseProgram = nullptr;
    PFNGLVERTEXARRAYATTRIBBINDINGPROC VertexArrayAttribBinding = nullptr;
    PFNGLVERTEXARRAYATTRIBFORMATPROC VertexArrayAttribFormat = nullptr;
    PFNGLVERTEXARRAYATTRIBIFORMATPROC VertexArrayAttribIFormat = nullptr;
    PFNGLVERTEXARRAYELEMENTBUFFERPROC VertexArrayElementBuffer = nullptr;
    PFNGLVERTEXARRAYVERTEXBUFFERSPROC VertexArrayVertexBuffers = nullptr;

private:
    HWND window{};
    HDC dc{};
    HGLRC context{}, bootstrap{};
    HDC priorDC = wglGetCurrentDC();
    HGLRC prior = wglGetCurrentContext();
    std::thread::id thread = std::this_thread::get_id();

    static void checkContext(bool condition, const char* message)
    {
        if (!condition) throw std::runtime_error(message);
    }
    static PROC lookup(const char* name)
    {
        PROC proc = wglGetProcAddress(name);
        const auto value = reinterpret_cast<std::intptr_t>(proc);
        return (value >= -1 && value <= 3) ? nullptr : proc;
    }
    static void APIENTRY debug(GLenum, GLenum type, GLuint, GLenum severity, GLsizei, const GLchar* msg,
                               const void* count) {
        if (type == GL_DEBUG_TYPE_ERROR || type == GL_DEBUG_TYPE_UNDEFINED_BEHAVIOR ||
            severity == GL_DEBUG_SEVERITY_HIGH) {
            ++*static_cast<int*>(const_cast<void*>(count));
            std::cerr << msg << '\n';
        }
    }


    void release() noexcept
    {
        if (std::this_thread::get_id() != thread) std::terminate();
        if (context && wglGetCurrentContext() == context && DebugMessageCallback)
            DebugMessageCallback(nullptr,nullptr);
        if (wglGetCurrentContext() != prior) wglMakeCurrent(priorDC,prior);
        if (bootstrap) wglDeleteContext(bootstrap);
        if (context) wglDeleteContext(context);
        if (dc) ReleaseDC(window,dc);
        if (window) DestroyWindow(window);
    }
    void initialize(bool diagnostics, bool requestResetNotification)
    {
        window = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 8, 8, nullptr, nullptr, nullptr, nullptr);
        checkContext(window != nullptr, "CreateWindowExW");
        dc = GetDC(window);
        checkContext(dc != nullptr,"GetDC");
        PIXELFORMATDESCRIPTOR p{};
        p.nSize = sizeof p;
        p.nVersion = 1;
        p.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
        p.iPixelType = PFD_TYPE_RGBA;
        p.cColorBits = 32;
        const int fmt = ChoosePixelFormat(dc, &p);
        checkContext(fmt && SetPixelFormat(dc, fmt, &p), "pixel format");
        bootstrap = wglCreateContext(dc);
        checkContext(bootstrap && wglMakeCurrent(dc, bootstrap), "WGL bootstrap");
        auto create = reinterpret_cast<PFNWGLCREATECONTEXTATTRIBSARBPROC>(lookup("wglCreateContextAttribsARB"));
        checkContext(create != nullptr, "WGL_ARB_create_context");
        auto extensions = reinterpret_cast<PFNWGLGETEXTENSIONSSTRINGARBPROC>(lookup("wglGetExtensionsStringARB"));
        const char* names = extensions ? extensions(dc) : nullptr;
        const bool robust = requestResetNotification && names &&
            (" "+std::string(names)+" ").find(" WGL_ARB_create_context_robustness ") != std::string::npos;
        const int attr[] = {WGL_CONTEXT_MAJOR_VERSION_ARB,4,WGL_CONTEXT_MINOR_VERSION_ARB,6,
            WGL_CONTEXT_PROFILE_MASK_ARB,WGL_CONTEXT_CORE_PROFILE_BIT_ARB,
            WGL_CONTEXT_FLAGS_ARB,diagnostics ? WGL_CONTEXT_DEBUG_BIT_ARB : 0,
            robust ? WGL_CONTEXT_RESET_NOTIFICATION_STRATEGY_ARB : 0, WGL_LOSE_CONTEXT_ON_RESET_ARB, 0};
        context = create(dc, nullptr, attr);
        wglMakeCurrent(nullptr,nullptr);
        wglDeleteContext(bootstrap);
        bootstrap = nullptr;
        checkContext(context && wglMakeCurrent(dc,context), "4.6 core context");
        GLint major=0, minor=0, profile=0;
        glGetIntegerv(GL_MAJOR_VERSION,&major);
        glGetIntegerv(GL_MINOR_VERSION,&minor);
        glGetIntegerv(GL_CONTEXT_PROFILE_MASK,&profile);
        checkContext(10*major+minor >= 46 && (profile & GL_CONTEXT_CORE_PROFILE_BIT), "wrong GL context");
        GLint flags = 0;
        glGetIntegerv(GL_CONTEXT_FLAGS,&flags);
        checkContext(!diagnostics || (flags & GL_CONTEXT_FLAG_DEBUG_BIT) != 0,"debug context unavailable");
        GLint strategy=0;
        glGetIntegerv(GL_RESET_NOTIFICATION_STRATEGY,&strategy);
        resetNotification = strategy==GL_LOSE_CONTEXT_ON_RESET;
        checkContext(!robust || resetNotification,"reset notification unavailable");
#define LOAD(name) name = reinterpret_cast<decltype(name)>(lookup("gl" #name)); checkContext(name != nullptr, "gl" #name)
        LOAD(AttachShader);
        LOAD(BindBuffer);
        LOAD(BindFramebuffer);
        LOAD(BlitNamedFramebuffer);
        LOAD(Enablei);
        LOAD(Disablei);
        LOAD(BindVertexArray);
        LOAD(CheckNamedFramebufferStatus);
        LOAD(CompileShader);
        LOAD(CreateBuffers);
        LOAD(CreateFramebuffers);
        LOAD(CreateProgram);
        LOAD(CreateShader);
        LOAD(CreateTextures);
        LOAD(CreateVertexArrays);
        LOAD(DebugMessageCallback);
        LOAD(DeleteBuffers);
        LOAD(DeleteFramebuffers);
        LOAD(DeleteProgram);
        LOAD(DeleteShader);
        LOAD(DeleteVertexArrays);
        LOAD(DisableVertexAttribArray);
        LOAD(EnableVertexArrayAttrib);
        LOAD(EnableVertexAttribArray);
        LOAD(GetIntegeri_v);
        LOAD(GetInteger64i_v);
        LOAD(BindBuffersBase);
        LOAD(BindBuffersRange);
        LOAD(ProgramUniform1i);
        LOAD(GetNamedBufferParameteriv);
        LOAD(GetNamedBufferSubData);
        LOAD(GetProgramiv);
        LOAD(GetShaderiv);
        LOAD(GetVertexArrayIndexediv);
        LOAD(GetVertexArrayiv);
        LOAD(LinkProgram);
        LOAD(NamedBufferStorage);
        LOAD(NamedFramebufferTexture);
        LOAD(ShaderSource);
        LOAD(TextureStorage2D);
        LOAD(TextureParameteri);
        LOAD(GetTextureParameteriv);
        LOAD(GetTextureLevelParameteriv);
        LOAD(IsFramebuffer);
        LOAD(UseProgram);
        LOAD(VertexArrayAttribBinding);
        LOAD(VertexArrayAttribFormat);
        LOAD(VertexArrayAttribIFormat);
        LOAD(VertexArrayElementBuffer);
        LOAD(VertexArrayVertexBuffers);
        LOAD(ClientWaitSync);
        LOAD(DeleteSync);
        LOAD(FenceSync);
        LOAD(GetNamedBufferParameteri64v);
        LOAD(MapNamedBufferRange);
        LOAD(DrawElementsBaseVertex);
        LOAD(MultiDrawElementsIndirect);
        LOAD(PrimitiveRestartIndex);
        LOAD(GetFramebufferAttachmentParameteriv);
        LOAD(GetGraphicsResetStatus);
        LOAD(NamedFramebufferDrawBuffers);
#undef LOAD
        if (diagnostics)
        {
            glEnable(GL_DEBUG_OUTPUT);
            glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
            DebugMessageCallback(debug,&errors);
        }
    }

public:
    int errors = 0;
    bool resetNotification = false;
    explicit Context(bool diagnostics=true, bool requestResetNotification=true)
    {
        try { initialize(diagnostics,requestResetNotification); }
        catch (...) { release(); throw; }
    }
    Context(const Context&) = delete;
    Context& operator=(const Context&) = delete;
    ~Context() { release(); }
    bool current() const noexcept
    {
        return std::this_thread::get_id()==thread && context && wglGetCurrentContext()==context;
    }
};
} // namespace render::gl46

#define LL_WINDOWS 1
#include "../../indra/llrender/llmeshsupply.h"
#include <chrono>
#include <unordered_map>
#include <new>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <random>
#include <sstream>

#define check(condition) do { if (!(condition)) throw std::runtime_error(#condition); } while (false)
#define llassert check
#define llassert_msg(condition, msg) check(condition)
#define llmin std::min
#define llmax std::max
#define LL_PROFILE_GPU_ZONE(name)
#define LL_ERRS() std::ostringstream()
#define LL_PROFILE_ZONE_SCOPED_CATEGORY_VERTEX
#define LL_PROFILE_ZONE_NAMED_CATEGORY_VERTEX(name)
#define LL_PROFILE_ZONE_NUM(value)
#define LL_WARNS_ONCE() std::ostringstream()
#define LL_ENDL "\n"
#define STOP_GLERROR check(glGetError() == GL_NO_ERROR)
using U8 = std::uint8_t;
using U16 = std::uint16_t;
using U32 = std::uint32_t;
using U64 = std::uint64_t;
using S32 = std::int32_t;
using F32 = float;
struct LLVector2 { float xy[2]; };
struct alignas(16) LLVector4a { float xyzw[4]; };
using LLVector4 = LLVector4a;
using LLColor4U = U32;

class LLVertexBuffer
{
public:
#include "layout.inc"
    inline static U32 sGLRenderBuffer{}, sGLRenderIndices{}, sLastMask{};
    static const U32 sTypeSize[TYPE_MAX];
    static constexpr GLenum sGLMode[]={GL_TRIANGLES};
    static U32 calcOffsets(const U32&,U32*,U32);
    llmesh::Volume* mVolume = nullptr;
    U32 mOffsets[TYPE_MAX]{};
    U32 mTypeMask = MAP_VERTEX | MAP_NORMAL | MAP_WEIGHT4;
    U32 mNumVerts = 8192, mNumIndices = 32772;
    U32 mSize = 48*mNumVerts, mIndicesSize = 2*mNumIndices;
    U32 mIndicesType = GL_UNSIGNED_SHORT, mIndicesStride = 2;
    GLuint mGLBuffer{}, mGLIndices{};
    U8* mMappedData{};
    U8* mMappedIndexData{};
    bool mMapped{};
    mutable U64 mPublishedRevision{};
    U64 publishedRevision() const;
    static U32 boundVertexArray();
    std::vector<MappedRegion> mMappedVertexRegions, mMappedIndexRegions;
    U32 getOffset(AttributeType type) const { return mOffsets[type]; }
    U32 getTypeMask() const { return mTypeMask; }
    bool hasDataType(AttributeType type) const { return getTypeMask() & (1u<<type); }
    U32 getNumVerts() const { return mNumVerts; }
    U32 getNumIndices() const { return mNumIndices; }
    U32 getSize() const { return mSize; }
    U32 getIndicesSize() const { return mIndicesSize; }
    static void flushBuffers();
    void setBuffer();
    void drawRangeFast(U32,U32,U32,U32,U32) const;
    void setupVertexBuffer();
    static void setupClientArrays(U32);
    static void unbind();
    static U32 calcVertexSize(const U32&);
    void genBuffer(U32);
    void genIndices(U32);
    bool createGLBuffer(U32);
    bool createGLIndices(U32);
    void destroyGLBuffer();
    void destroyGLIndices();
    bool updateNumVerts(U32);
    bool updateNumIndices(U32);
    bool allocateBuffer(U32,U32);
    bool allocateVolume(U32,U32);
    void zeroFill();
    void _mapBuffer();
    void _unmapBuffer();
    void unmapBuffer();
    void flush_vbo(GLenum,U32,U32,void*,U8*);
    U8* mapVertexBuffer(AttributeType,U32,S32 = -1);
    U8* mapIndexBuffer(U32,S32 = -1);
    void setIndexData(const U16*);
    void setIndexData(const U32*);
    void setPositionData(const LLVector4a*,U32,U32);
};
using VB = LLVertexBuffer;
struct LLGLSLShader
{
    U32 mAttributeMask = VB::MAP_VERTEX;
    GLuint mProgramObject{};
    inline static GLuint sCurBoundShader{};
    inline static LLGLSLShader* sCurBoundShaderPtr{};
};
static struct { float mGLVersion = 4.6f; bool mIsApple = false; } gGLManager;
static bool failAllocation{};
static void* ll_aligned_malloc_16(size_t bytes)
{
    if (failAllocation) { failAllocation=false; return nullptr; }
    return _aligned_malloc(bytes,16);
}
static void ll_aligned_free_16(void* ptr) { _aligned_free(ptr); }
static void delete_buffers(int, GLuint*);
static GLuint gen_buffer() { throw std::runtime_error("unexpected Apple path"); }
static void glBufferData(GLenum,U32,U8*,GLenum) { throw std::runtime_error("unexpected Apple path"); }

static render::gl46::Context* api;
static void delete_buffers(int count, GLuint* names) { api->DeleteBuffers(count,names); }
static PFNGLBINDVERTEXBUFFERSPROC glBindVertexBuffers;
static PFNGLDRAWRANGEELEMENTSPROC glDrawRangeElements;
static PFNGLDRAWRANGEELEMENTSBASEVERTEXPROC glDrawRangeElementsBaseVertex;
static PFNGLVERTEXATTRIBPOINTERPROC glVertexAttribPointer;
static PFNGLVERTEXATTRIBIPOINTERPROC glVertexAttribIPointer;
static PFNGLBUFFERSUBDATAPROC targetUpload;
static PFNGLNAMEDBUFFERSUBDATAPROC namedUpload;
static unsigned binds, namedCalls, targetCalls;
struct Write { GLuint buffer; GLintptr first; GLsizeiptr size; };
static std::vector<Write> writes;
static GLuint state(GLenum key)
{
    GLint value{};
    glGetIntegerv(key, &value);
    return GLuint(value);
}
static void glBindBuffer(GLenum target, GLuint buffer)
{
    ++binds;
    api->BindBuffer(target,buffer);
}
static void APIENTRY named(GLuint buffer, GLintptr first, GLsizeiptr size, const void* data)
{
    writes.push_back({buffer,first,size});
    ++namedCalls;
    namedUpload(buffer,first,size,data);
}
static PFNGLNAMEDBUFFERSUBDATAPROC glNamedBufferSubData = named;
static void glBufferSubData(GLenum target, GLintptr first, GLsizeiptr size, const void* data)
{
    check(target == GL_ARRAY_BUFFER);
    const GLuint buffer = state(GL_ARRAY_BUFFER_BINDING);
    writes.push_back({buffer,first,size});
    ++targetCalls;
    targetUpload(target,first,size,data);
}
#define glCreateVertexArrays api->CreateVertexArrays
#define glDeleteVertexArrays api->DeleteVertexArrays
#define glBindVertexArray api->BindVertexArray
#define glEnableVertexArrayAttrib api->EnableVertexArrayAttrib
#define glVertexArrayAttribFormat api->VertexArrayAttribFormat
#define glVertexArrayAttribIFormat api->VertexArrayAttribIFormat
#define glVertexArrayAttribBinding api->VertexArrayAttribBinding
// The fixture may inspect GL state directly. Production recycling must
// use the CPU binding records, even for inactive vertex arrays.
static U32 vaoReads{};
#define glGetVertexArrayiv(...) (++vaoReads,api->GetVertexArrayiv(__VA_ARGS__))
#define glGetVertexArrayIndexediv(...) (++vaoReads,api->GetVertexArrayIndexediv(__VA_ARGS__))
#define glVertexArrayElementBuffer api->VertexArrayElementBuffer
#define glVertexArrayVertexBuffers api->VertexArrayVertexBuffers
#define glDisableVertexAttribArray api->DisableVertexAttribArray
#define glEnableVertexAttribArray api->EnableVertexAttribArray
#include "viewer.inc"
#include "vertex_device.h"
#include "vertex_owner.h"
#include "frame_targets.h"

// Two independent checks. Read every GPU byte and require exactly one
// upload per dirty byte, in maximal chunks of at most 64 KiB.
struct Storage
{
    GLuint name{};
    std::vector<U8> cpu, expected, dirty;
    explicit Storage(U32 size) : cpu(size,0xca), expected(size,0x7e), dirty(size)
    {
        api->CreateBuffers(1,&name);
        api->NamedBufferStorage(name,size,expected.data(),GL_DYNAMIC_STORAGE_BIT);
    }
    ~Storage() { api->DeleteBuffers(1,&name); }
    void mark(U32 offset, U32 size, U8 value)
    {
        std::fill_n(expected.begin()+offset,size,value);
        std::fill_n(dirty.begin()+offset,size,U8(1));
    }
    void markBytes(U32 offset, const void* src, U32 size)
    {
        check(offset+size<=expected.size());
        std::memcpy(expected.data()+offset,src,size);
        std::fill_n(dirty.begin()+offset,size,U8(1));
    }
    void verify(size_t& next)
    {
        auto readback = expected;
        std::fill(readback.begin(),readback.end(),0);
        api->GetNamedBufferSubData(name,0,GLsizeiptr(readback.size()),readback.data());
        check(readback == expected);
        for (size_t i = 0; i < dirty.size(); )
        {
            if (!dirty[i]) { ++i; continue; }
            const size_t start = i;
            while (i < dirty.size() && dirty[i] && i-start < 65536) ++i;
            check(next < writes.size());
            const Write& w = writes[next++];
            check(w.buffer == name && size_t(w.first) == start && size_t(w.size) == i-start);
        }
        std::fill(dirty.begin(),dirty.end(),0);
    }
};

struct Test : VB
{
    Storage vertex{mSize}, index{mIndicesSize};
    Test()
    {
        mOffsets[TYPE_NORMAL] = mNumVerts*16;
        mOffsets[TYPE_WEIGHT4] = mNumVerts*32;
        mGLBuffer = vertex.name;
        mGLIndices = index.name;
        mMappedData = vertex.cpu.data();
        mMappedIndexData = index.cpu.data();
    }
    void edit(AttributeType type, U32 pos, U32 count, U8 value)
    {
        if (type == TYPE_INDEX)
        {
            std::memset(mapIndexBuffer(pos,S32(count)),value,count*2);
            index.mark(pos*2,count*2,value);
        }
        else
        {
            std::memset(mapVertexBuffer(type,pos,S32(count)),value,count*16);
            vertex.mark(mOffsets[type]+pos*16,count*16,value);
        }
    }
    void verify()
    {
        unmapBuffer();
        size_t next = 0;
        vertex.verify(next);
        index.verify(next);
        check(next == writes.size() && !mMapped && sMappedBuffers.empty());
        writes.clear();
        check(glGetError() == GL_NO_ERROR && !api->errors);
    }
    void drawBindings()
    {
        setBuffer();
        GLint stream{};
        api->GetIntegeri_v(GL_VERTEX_BINDING_BUFFER,0,&stream);
        check(GLuint(stream) == mGLBuffer && sGLRenderBuffer == mGLBuffer);
        check(state(GL_ELEMENT_ARRAY_BUFFER_BINDING) == mGLIndices && sGLRenderIndices == mGLIndices);
    }
};

// Two adjacent five-vertex regions in the same pair of GL buffers.
// The CPU planes include alignment holes after UV and colour. Base
// vertices are applied by the draw, not baked into the VAO stream bases.
struct Slice : VB
{
    llmesh::Volume volume;
    std::array<U8,240> local{};
    std::array<U8,24> elements{};
    Slice(Storage& vertices,Storage& indices,U32 base,U32 offset)
    {
        mVolume=&volume;
        volume.epoch=42;
        mGLBuffer=volume.vertices=vertices.name;
        mGLIndices=volume.indices=indices.name;
        mTypeMask=volume.layout=MAP_VERTEX|MAP_NORMAL|MAP_TEXCOORD0|MAP_COLOR|MAP_TEXTURE_INDEX;
        volume.vertexCapacity=32;
        volume.indexCapacity=128;
        volume.baseVertex=base;
        volume.indexOffset=offset;
        mNumVerts=5;
        mNumIndices=12;
        mSize=calcOffsets(mTypeMask,mOffsets,mNumVerts);
        mIndicesSize=2*mNumIndices;
        mMappedData=local.data();
        mMappedIndexData=elements.data();
        check(mSize==local.size() && mIndicesSize==elements.size());
        check(mOffsets[TYPE_NORMAL]==80 && mOffsets[TYPE_TEXCOORD0]==160 && mOffsets[TYPE_COLOR]==208);
        check(calcOffsets(mTypeMask,volume.planes,volume.vertexCapacity)==vertices.expected.size());
    }
};

static void arena(LLGLSLShader& shader)
{
    llmesh::Supply supply{};
    supply.epoch=42;
    llmesh::active=&supply;
    Storage vertices(32*44),indices(128);
    Slice left(vertices,indices,4,32),right(vertices,indices,9,56);
    const auto verify=[&] {
        VB::flushBuffers();
        size_t next=0;
        vertices.verify(next);
        indices.verify(next);
        check(next==writes.size() && sMappedBuffers.empty() && glGetError()==GL_NO_ERROR);
        writes.clear();
    };
    const auto before=binds;
    right.zeroFill();
    vertices.mark(9*16,80,0);
    vertices.mark(512+9*16,80,0);
    vertices.mark(1024+9*8,40,0);
    vertices.mark(1280+9*4,20,0);
    indices.mark(56,24,0);
    verify();

    // A single dirty region straddles the end of one plane and the
    // beginning of the next. A separate direct write spans UV padding.
    std::memset(left.mapVertexBuffer(VB::TYPE_VERTEX,3,2),0x51,32);
    std::memset(left.mapVertexBuffer(VB::TYPE_NORMAL,0,3),0x52,48);
    check(left.mMappedVertexRegions.size()==1);
    std::memset(left.mapIndexBuffer(2,3),0x53,6);
    vertices.mark(7*16,32,0x51);
    vertices.mark(512+4*16,48,0x52);
    indices.mark(32+4,6,0x53);
    verify();
    U8 across[24];
    std::memset(across,0x54,sizeof across);
    std::memset(across+8,0xda,8);
    std::memset(across+16,0x55,8);
    left.flush_vbo(GL_ARRAY_BUFFER,192,215,across,left.mMappedData);
    vertices.mark(1024+8*8,8,0x54);
    vertices.mark(1280+4*4,8,0x55);
    verify();
    // Keep an unmapped hole between two edits. Its GL contents come
    // from the direct write above and its CPU bytes are deliberately stale.
    std::memset(left.mapVertexBuffer(VB::TYPE_COLOR,0,1),0x56,4);
    std::memset(left.mapVertexBuffer(VB::TYPE_COLOR,2,1),0x57,4);
    vertices.mark(1280+4*4,4,0x56);
    vertices.mark(1280+6*4,4,0x57);
    verify();

    using Pixel=std::array<U8,4>;
    const Pixel red{231,11,45,63},green{11,243,29,71};
    const auto fill=[&](Slice& slice,U32 start,Pixel color) {
        LLVector4a p[3]={{{-1,-1,0,0}},{{3,-1,0,0}},{{-1,3,0,0}}};
        const U32 unit=color[3];
        for (auto& v:p) std::memcpy(&v.xyzw[3],&unit,sizeof unit);
        slice.setPositionData(p,start,3);
        const auto first=slice.volume.baseVertex+start;
        vertices.markBytes(first*16,p,sizeof p);
        const Pixel colors[3]={color,color,color};
        std::memcpy(slice.mapVertexBuffer(VB::TYPE_COLOR,start,3),colors,sizeof colors);
        vertices.markBytes(1280+first*4,colors,sizeof colors);
        verify();
    };
    fill(left,0,red);
    fill(right,1,green);
    const U16 shorts[12]={0,0,0,0,1,2};
    left.setIndexData(shorts);
    indices.markBytes(32,shorts,sizeof shorts);
    verify();
    const U32 wide[6]={};
    right.setIndexData(wide);
    check(right.mNumIndices==6 && right.mIndicesStride==4 && right.mIndicesType==GL_UNSIGNED_INT);
    indices.markBytes(56,wide,sizeof wide);
    verify();
    U32 patch[3]={1,2,3};
    right.flush_vbo(GL_ELEMENT_ARRAY_BUFFER,12,23,patch,right.mMappedIndexData);
    indices.markBytes(56+12,patch,sizeof patch);
    verify();
    check(binds==before);

    // Run the extracted drawRangeFast twice on the same VAO layout.
    // Alpha in the output is read from the texture-index alias at +12.
    const GLuint program=api->CreateProgram();
    const auto attach=[&](GLenum kind,const char* source) {
        const GLuint part=api->CreateShader(kind);
        api->ShaderSource(part,1,&source,nullptr);
        api->CompileShader(part);
        GLint compiled=0;
        api->GetShaderiv(part,GL_COMPILE_STATUS,&compiled);
        check(compiled);
        api->AttachShader(program,part);
        api->DeleteShader(part);
    };
    attach(GL_VERTEX_SHADER,R"(#version 460 core
layout(location=0) in vec3 p;
layout(location=6) in vec4 color;
layout(location=13) in uint unit;
flat out vec4 signal;
void main() { gl_Position=vec4(p,1); signal=vec4(color.rgb,float(unit)/255.0); }
)");
    attach(GL_FRAGMENT_SHADER,R"(#version 460 core
flat in vec4 signal;
layout(location=0) out vec4 result;
void main() { result=signal; result.b+=float(gl_PrimitiveID)/255.0; }
)");
    api->LinkProgram(program);
    GLint linked=0;
    api->GetProgramiv(program,GL_LINK_STATUS,&linked);
    check(linked);
    api->UseProgram(program);
    GLuint fbo{},target{};
    api->CreateTextures(GL_TEXTURE_2D,1,&target);
    api->TextureStorage2D(target,1,GL_RGBA8,8,8);
    api->CreateFramebuffers(1,&fbo);
    api->NamedFramebufferTexture(fbo,GL_COLOR_ATTACHMENT0,target,0);
    check(api->CheckNamedFramebufferStatus(fbo,GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE);
    api->BindFramebuffer(GL_FRAMEBUFFER,fbo);
    glViewport(0,0,8,8);
    glDisable(GL_DITHER);
    shader.mAttributeMask=left.mTypeMask;
    const auto draw=[&](Slice& slice,U32 start,Pixel expected) {
        slice.setBuffer();
        glClear(GL_COLOR_BUFFER_BIT);
        slice.drawRangeFast(0,start,start+2,3,3);
        std::array<Pixel,64> pixels{};
        glReadPixels(0,0,8,8,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
        for (auto pixel:pixels) check(pixel==expected);
    };
    draw(left,0,red);
    draw(right,1,green);
    draw(left,0,red);
    check(binds==before+1 && state(GL_ELEMENT_ARRAY_BUFFER_BINDING)==indices.name);
    const GLuint pageVAO = VB::boundVertexArray();
    VB::setupClientArrays(VB::MAP_VERTEX);
    check(pageVAO && pageVAO!=VB::boundVertexArray());
    llmesh::discardBindings(vertices.name, indices.name);
    GLint bound=-1;
    api->GetVertexArrayiv(pageVAO, GL_ELEMENT_ARRAY_BUFFER_BINDING, &bound);
    check(!bound);
    api->GetVertexArrayIndexediv(pageVAO, VB::TYPE_COLOR, GL_VERTEX_BINDING_BUFFER, &bound);
    check(!bound);
    draw(right,1,green);
    check(VB::boundVertexArray()==pageVAO);
    supply.epoch=43;
    left.zeroFill();
    verify();
    llmesh::restoreBindings();
    llmesh::active=nullptr;
    right.zeroFill();
    verify();
    device_test::run(shader);
    owner_test::run(shader,program,fbo,target);
    frame_test::run();
    api->BindFramebuffer(GL_FRAMEBUFFER,0);
    api->DeleteFramebuffers(1,&fbo);
    glDeleteTextures(1,&target);
    api->UseProgram(0);
    api->DeleteProgram(program);
    std::cout << "Arena partial writes, neighbouring slices, alignment holes and U16/U32 base-vertex pixels passed\n";
}

static U32 detached{},released{};
static GLuint pageV{},pageI{};
static U32 immutable(U32 bytes) noexcept
{
    GLuint name{};
    api->CreateBuffers(1,&name);
    api->NamedBufferStorage(name,bytes,nullptr,GL_DYNAMIC_STORAGE_BIT);
    return name;
}

static void allocation(LLGLSLShader& shader,GLuint host)
{
    llmesh::Supply supply{};
    supply.epoch=42;
    supply.allocate=immutable;
    supply.detach=[](U32) noexcept -> llmesh::Receipt { ++detached; return {42,9}; };
    supply.acquire=[](llmesh::Region& r,U32 mask,U32,U32,U32) noexcept {
        r={42,17,pageV,pageI,2,16,32,128,mask};
        return true;
    };
    supply.release=[](const llmesh::Region& r) noexcept { if (r.token==17) ++released; };
    llmesh::active=&supply;
    LLDefaultVBOPool pool;
    sVBOPool=&pool;
    const auto fresh=[](VB& v,U32 layout) {
        v.mTypeMask=layout;
        v.mSize=v.mIndicesSize=v.mNumVerts=v.mNumIndices=0;
    };
    const auto release=[](VB& v) {
        v.destroyGLBuffer();
        v.destroyGLIndices();
    };
    VB a,b,c;
    fresh(a,VB::MAP_VERTEX|VB::MAP_NORMAL|VB::MAP_TEXCOORD0);
    fresh(b,a.mTypeMask);
    fresh(c,VB::MAP_VERTEX|VB::MAP_TEXCOORD0|VB::MAP_TEXCOORD1|VB::MAP_COLOR|VB::MAP_EMISSIVE);
    check(a.allocateBuffer(8,12));
    GLint result=0;
    api->GetNamedBufferParameteriv(a.mGLBuffer,GL_BUFFER_IMMUTABLE_STORAGE,&result);
    check(result==GL_TRUE);
    const auto original=a.mGLBuffer, elements=a.mGLIndices;
    const auto publication=a.publishedRevision();
    shader.mAttributeMask=VB::MAP_VERTEX|VB::MAP_TEXCOORD0;
    a.setBuffer();
    const auto first=VB::boundVertexArray();
    api->GetVertexArrayIndexediv(first,VB::TYPE_TEXCOORD0,GL_VERTEX_BINDING_OFFSET,&result);
    check(result==256);
    shader.mAttributeMask=VB::MAP_VERTEX;
    a.setBuffer();
    VB::unbind();
    check(VB::boundVertexArray()!=first && VB::boundVertexArray()==state(GL_VERTEX_ARRAY_BINDING));
    release(a);
    check(detached==2);
    for (GLuint vao:{first,VB::boundVertexArray()})
    {
        api->GetVertexArrayIndexediv(vao,VB::TYPE_VERTEX,GL_VERTEX_BINDING_BUFFER,&result);
        check(!result);
        api->GetVertexArrayiv(vao,GL_ELEMENT_ARRAY_BUFFER_BINDING,&result);
        check(!result);
    }
    supply.completed=8;
    check(b.allocateBuffer(8,12));
    check(original!=b.mGLBuffer && elements!=b.mGLIndices);
    // A newer host-only return must remain accessible while the older
    // device pair is waiting for its fence, even in the same size class.
    const auto hostVertex=b.mGLBuffer, hostIndex=b.mGLIndices;
    const auto detach=supply.detach;
    supply.detach=[](U32) noexcept -> llmesh::Receipt { return {}; };
    release(b);
    supply.detach=detach;
    fresh(b,a.mTypeMask);
    check(b.allocateBuffer(8,12));
    check(b.mGLBuffer==hostVertex && b.mGLIndices==hostIndex);
    supply.completed=9;
    check(c.allocateBuffer(8,12));
    check(original==c.mGLBuffer && elements==c.mGLIndices && publication!=c.publishedRevision());
    shader.mAttributeMask=VB::MAP_VERTEX|VB::MAP_TEXCOORD0;
    c.setBuffer();
    check(VB::boundVertexArray()==first);
    api->GetVertexArrayIndexediv(first,VB::TYPE_TEXCOORD0,GL_VERTEX_BINDING_OFFSET,&result);
    check(result==128);
    release(b);
    release(c);
    check(!vaoReads);

    pageV=immutable(32*40);
    pageI=immutable(128);
    VB v;
    fresh(v,a.mTypeMask);
    check(v.allocateVolume(8,12) && v.mVolume && v.mGLBuffer==pageV && v.mGLIndices==pageI);
    v.setBuffer();
    check(v.allocateBuffer(4,6) && !v.mVolume && v.mGLBuffer!=pageV && v.mGLIndices!=pageI);
    check(released==1);
    release(v);
    fresh(v,a.mTypeMask);
    failAllocation=true;
    check(v.allocateVolume(8,12) && !v.mVolume && released==2);
    release(v);
    fresh(v,a.mTypeMask);
    check(v.allocateVolume(8,12) && v.mVolume);
    supply.epoch=43;
    release(v);
    check(released==2);
    llmesh::discardBindings(pageV,pageI);
    api->DeleteBuffers(1,&pageV);
    api->DeleteBuffers(1,&pageI);
    llmesh::restoreBindings();
    check(VB::boundVertexArray()==host && state(GL_VERTEX_ARRAY_BINDING)==host);
    llmesh::active=nullptr;
    sVBOPool=nullptr;
    std::cout << "Immutable pool, receipt reuse, VAO detachment, new layout and volume retirement passed\n";
}

static void abandon(GLuint host)
{
    llmesh::Supply supply{};
    supply.epoch=55;
    llmesh::active=&supply;
    VB::setupClientArrays(VB::MAP_VERTEX);
    const GLuint orphan=VB::boundVertexArray();
    check(orphan && orphan!=host);
    // Drop the CPU cache while the GL context is unavailable. Restoring
    // the context should show that no driver state was touched.
    const auto dc=wglGetCurrentDC();
    const auto context=wglGetCurrentContext();
    check(wglMakeCurrent(nullptr,nullptr));
    llmesh::abandonBindings();
    llmesh::active=nullptr;
    check(wglMakeCurrent(dc,context));
    check(sVaoByMask.empty() && !sCurrentArray && !sBoundVao);
    check(state(GL_VERTEX_ARRAY_BINDING)==orphan);
    api->BindVertexArray(host);
    api->DeleteVertexArrays(1,&orphan);
    check(VB::boundVertexArray()==host && !vaoReads);
    std::cout << "Lost-context abandonment and query-free VAO recycling passed\n";
}

static void run()
{
    LLGLSLShader shader;
    LLGLSLShader::sCurBoundShaderPtr = &shader;
    GLuint host{};
    api->CreateVertexArrays(1,&host);
    api->BindVertexArray(host);
    check(VB::boundVertexArray()==host);
    llmesh::Supply supply{};
    supply.epoch=42;
    llmesh::active=&supply;
    Test other, t;
    other.drawBindings();
    const auto emptyRevision=t.publishedRevision();
    check(emptyRevision && emptyRevision==t.publishedRevision() && emptyRevision!=other.publishedRevision());
    check(VB::boundVertexArray() && VB::boundVertexArray()!=host);
    api->BindBuffer(GL_ARRAY_BUFFER,other.mGLBuffer);
    binds = 0;

    // Disjoint regions joined by a later edit. Leave one position
    // populated by a direct setter, with deliberately stale CPU data.
    LLVector4a direct{};
    std::memset(&direct,0x37,sizeof direct);
    t.setPositionData(&direct,6,1);
    const auto directRevision=t.publishedRevision();
    check(directRevision && directRevision!=emptyRevision);
    t.vertex.mark(6*16,16,0x37);
    t.verify();
    for (auto attr : {VB::TYPE_VERTEX, VB::TYPE_INDEX})
    {
        t.edit(attr,0,0,0);
        t.edit(attr,0,2,1);
        t.edit(attr,3,2,2);
        t.edit(attr,1,3,3);
        t.edit(attr,5,1,4);
        t.edit(attr,7,2,5);
    }
    t.verify();
    check(namedCalls == 5 && !targetCalls);
    check(t.publishedRevision()!=directRevision);
    std::mt19937 rng(4711);
    for (int i = 0; i < 4000; ++i)
    {
        const auto start = U32(rng()%8176);
        const auto count = U32(rng()%17);
        t.edit((i&1) ? VB::TYPE_NORMAL : VB::TYPE_INDEX, start, count, U8(i));
    }
    t.verify();
    check(state(GL_VERTEX_ARRAY_BINDING) == sBoundVao && !binds);
    check(state(GL_ARRAY_BUFFER_BINDING) == other.mGLBuffer && VB::sGLRenderBuffer == other.mGLBuffer);
    check(state(GL_ELEMENT_ARRAY_BUFFER_BINDING) == other.mGLIndices && VB::sGLRenderIndices == other.mGLIndices);

    // Track new revisions across interleaved adjacent streams.
    Test rig;
    const auto before = namedCalls;
    for (U32 i = 0; i < rig.mNumVerts; ++i)
    {
        rig.edit(VB::TYPE_VERTEX,i,1,10);
        rig.edit(VB::TYPE_NORMAL,i,1,11);
        rig.edit(VB::TYPE_WEIGHT4,i,1,12);
        rig.edit(VB::TYPE_INDEX,i*4,4,13);
    }
    check(rig.mMappedVertexRegions.size() <= 3 && rig.mMappedIndexRegions.size() == 1);
    rig.verify();
    check(namedCalls-before == 7 && !binds);
    rig.edit(VB::TYPE_INDEX,32768,4,14);
    rig.verify();
    auto token = rig.publishedRevision();
    check(token);
    rig.edit(VB::TYPE_NORMAL,15,2,15);
    rig.verify();
    check(rig.publishedRevision()!=token);
    token=rig.publishedRevision();
    rig.edit(VB::TYPE_VERTEX,18,3,16);
    check(!rig.publishedRevision());
    rig.drawBindings(); // implicit unmap, followed by explicit flush
    rig.verify();
    check(binds == 1); // only setBuffer's index binding
    check(rig.publishedRevision() && rig.publishedRevision()!=token);
    token=rig.publishedRevision();
    std::vector<U32> indices(rig.mNumIndices/2,0x43434343);
    rig.setIndexData(indices.data());
    rig.index.mark(0,rig.mIndicesSize,0x43);
    rig.verify();
    check(rig.publishedRevision()!=token);
    check(!targetCalls && binds == 1);
    std::cout << "DSA " << namedCalls << " writes, interleaved 32768 edits in 7 writes, "
              << "upload-only binds 0, byte coverage and publication revisions passed\n";

    // Simulate missing named dispatch and then an older advertised cap.
    // GL_ARRAY_BUFFER does not follow the VAO stream binding.
    t.drawBindings();
    check(state(GL_ARRAY_BUFFER_BINDING) == other.mGLBuffer);
    glNamedBufferSubData = nullptr;
    auto saved = namedCalls;
    t.zeroFill();
    t.vertex.mark(0,t.mSize,0);
    t.index.mark(0,t.mIndicesSize,0);
    t.verify();
    check(namedCalls == saved && targetCalls == 8);
    check(state(GL_ARRAY_BUFFER_BINDING) == other.mGLBuffer && VB::sGLRenderBuffer == t.mGLBuffer);
    check(state(GL_ELEMENT_ARRAY_BUFFER_BINDING) == t.mGLIndices && VB::sGLRenderIndices == t.mGLIndices);
    glNamedBufferSubData = named;
    llmesh::restoreBindings();
    check(VB::boundVertexArray()==host && state(GL_VERTEX_ARRAY_BINDING)==host);
    gGLManager.mGLVersion = 4.4f;
    VB::setupClientArrays(shader.mAttributeMask);
    other.drawBindings();
    t.edit(VB::TYPE_VERTEX,1,4097,0xb4);
    t.edit(VB::TYPE_INDEX,1,32769,0xb5);
    t.verify();
    check(state(GL_ARRAY_BUFFER_BINDING) == other.mGLBuffer && VB::sGLRenderBuffer == other.mGLBuffer);
    check(state(GL_ELEMENT_ARRAY_BUFFER_BINDING) == other.mGLIndices && VB::sGLRenderIndices == other.mGLIndices);
    t.drawBindings();
    check(namedCalls == saved && targetCalls == 12);
    gGLManager.mGLVersion = 4.6f;
    arena(shader);
    check(state(GL_VERTEX_ARRAY_BINDING)==host && VB::boundVertexArray()==host);
    check(!has_gl46_vao());
    allocation(shader,host);
    abandon(host);
    api->DeleteVertexArrays(1,&host);
    std::cout << "Fallback " << targetCalls << " writes, dispatch and draw bindings passed\n";
}

int main()
{
    try
    {
        render::gl46::Context gl;
        api = &gl;
        glBindVertexBuffers = reinterpret_cast<PFNGLBINDVERTEXBUFFERSPROC>(wglGetProcAddress("glBindVertexBuffers"));
        glDrawRangeElements = reinterpret_cast<PFNGLDRAWRANGEELEMENTSPROC>(wglGetProcAddress("glDrawRangeElements"));
        glDrawRangeElementsBaseVertex = reinterpret_cast<PFNGLDRAWRANGEELEMENTSBASEVERTEXPROC>(wglGetProcAddress("glDrawRangeElementsBaseVertex"));
        glVertexAttribPointer = reinterpret_cast<PFNGLVERTEXATTRIBPOINTERPROC>(wglGetProcAddress("glVertexAttribPointer"));
        glVertexAttribIPointer = reinterpret_cast<PFNGLVERTEXATTRIBIPOINTERPROC>(wglGetProcAddress("glVertexAttribIPointer"));
        targetUpload = reinterpret_cast<PFNGLBUFFERSUBDATAPROC>(wglGetProcAddress("glBufferSubData"));
        namedUpload = reinterpret_cast<PFNGLNAMEDBUFFERSUBDATAPROC>(wglGetProcAddress("glNamedBufferSubData"));
        check(glBindVertexBuffers && glVertexAttribPointer && glVertexAttribIPointer && targetUpload && namedUpload);
        check(glDrawRangeElements && glDrawRangeElementsBaseVertex);
        run();
        check(!gl.errors && glGetError() == GL_NO_ERROR);
        std::cout << glGetString(GL_VERSION) << ", no debug errors\n";
    }
    catch (const std::exception& e)
    {
        std::cerr << "Vertex upload failed at " << e.what() << '\n';
        return 1;
    }
}

// SPDX-License-Identifier: GPL-3.0-or-later
// Real viewer upload, dirty regions, revision tracking and setBuffer.
// The fixture supplies the storage, a pre-selected VAO and the shader's attribute mask.
#include "../gl46/context_win32.h"
#include "../../../indra/llrender/llriggedrevision.h"
#include <algorithm>
#include <atomic>
#include <cstring>
#include <random>
#include <sstream>

#define check(condition) do { if (!(condition)) throw std::runtime_error(#condition); } while (false)
#define LL_WINDOWS 1
#define llassert check
#define llassert_msg(condition, msg) check(condition)
#define llmin std::min
#define llmax std::max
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
    void setupVertexBuffer();
    void setupClientArrays(U32) { throw std::runtime_error("unexpected VAO switch"); }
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
    inline static LLGLSLShader* sCurBoundShaderPtr{};
};
static struct { float mGLVersion = 4.6f; bool mIsApple = false; } gGLManager;
static U32 sBoundVao, sBoundVaoBuffer, sBoundVaoMask;
static bool has_gl46_vao() { return gGLManager.mGLVersion >= 4.5f; }
static void delete_buffers(int, GLuint*) { throw std::runtime_error("unexpected Apple path"); }
static GLuint gen_buffer() { throw std::runtime_error("unexpected Apple path"); }
static void glBufferData(GLenum,U32,U8*,GLenum) { throw std::runtime_error("unexpected Apple path"); }

static render::gl46::Context* api;
static PFNGLBINDVERTEXBUFFERSPROC glBindVertexBuffers;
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
#include "viewer.inc"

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
        sRiggedMirrors.allocate(this,rigged_layout(*this));
    }
    ~Test() { sRiggedMirrors.forget(this); }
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

static void run()
{
    LLGLSLShader shader;
    LLGLSLShader::sCurBoundShaderPtr = &shader;
    sRiggedOwner = true;
    api->CreateVertexArrays(1,&sBoundVao);
    api->BindVertexArray(sBoundVao);
    VB::sLastMask = shader.mAttributeMask;
    Test other, t;
    other.drawBindings();
    const auto emptyRevision=t.publishedRevision();
    check(emptyRevision && emptyRevision==t.publishedRevision() && emptyRevision!=other.publishedRevision());
    check(VB::boundVertexArray()==sBoundVao);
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

    // Independent mirror tracking and interleaved adjacent streams.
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
    check(namedCalls-before == 7 && !binds && !llriggedrevision::current(&rig));
    rig.edit(VB::TYPE_INDEX,32768,4,14);
    rig.verify();
    auto token = llriggedrevision::current(&rig);
    check(token);
    rig.edit(VB::TYPE_NORMAL,15,2,15);
    rig.verify();
    check(llriggedrevision::current(&rig) == token);
    rig.edit(VB::TYPE_VERTEX,18,3,16);
    check(!llriggedrevision::current(&rig));
    rig.drawBindings(); // implicit unmap, followed by explicit flush
    rig.verify();
    check(binds == 1); // only setBuffer's index binding
    check(llriggedrevision::current(&rig) && llriggedrevision::current(&rig) != token);
    std::vector<U32> indices(rig.mNumIndices/2,0x43434343);
    rig.setIndexData(indices.data());
    rig.index.mark(0,rig.mIndicesSize,0x43);
    rig.verify();
    check(!llriggedrevision::current(&rig));
    check(!targetCalls && binds == 1);
    std::cout << "DSA " << namedCalls << " writes, interleaved 32768 edits in 7 writes, "
              << "upload-only binds 0, byte coverage and rigged revisions passed\n";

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
    gGLManager.mGLVersion = 4.4f;
    other.drawBindings();
    t.edit(VB::TYPE_VERTEX,1,4097,0xb4);
    t.edit(VB::TYPE_INDEX,1,32769,0xb5);
    t.verify();
    check(state(GL_ARRAY_BUFFER_BINDING) == other.mGLBuffer && VB::sGLRenderBuffer == other.mGLBuffer);
    check(state(GL_ELEMENT_ARRAY_BUFFER_BINDING) == other.mGLIndices && VB::sGLRenderIndices == other.mGLIndices);
    t.drawBindings();
    check(namedCalls == saved && targetCalls == 12);
    api->DeleteVertexArrays(1,&sBoundVao);
    std::cout << "Fallback " << targetCalls << " writes, dispatch and draw bindings passed\n";
}

int main()
{
    try
    {
        render::gl46::Context gl;
        api = &gl;
        glBindVertexBuffers = reinterpret_cast<PFNGLBINDVERTEXBUFFERSPROC>(wglGetProcAddress("glBindVertexBuffers"));
        glVertexAttribPointer = reinterpret_cast<PFNGLVERTEXATTRIBPOINTERPROC>(wglGetProcAddress("glVertexAttribPointer"));
        glVertexAttribIPointer = reinterpret_cast<PFNGLVERTEXATTRIBIPOINTERPROC>(wglGetProcAddress("glVertexAttribIPointer"));
        targetUpload = reinterpret_cast<PFNGLBUFFERSUBDATAPROC>(wglGetProcAddress("glBufferSubData"));
        namedUpload = reinterpret_cast<PFNGLNAMEDBUFFERSUBDATAPROC>(wglGetProcAddress("glNamedBufferSubData"));
        check(glBindVertexBuffers && glVertexAttribPointer && glVertexAttribIPointer && targetUpload && namedUpload);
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

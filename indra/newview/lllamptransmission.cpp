// SPDX-License-Identifier: GPL-3.0-or-later
#include "llviewerprecompiledheaders.h"
#include "lllamptransmission.h"
#include "llgl.h"

namespace lltint
{
void Cache::prepare(bool enabled)
{
#if LL_WINDOWS
    if (!enabled)
    {
        if (mAttempted) release();
        return;
    }
    if (mAttempted) return;
    mAttempted = true;
    if (!glCreateBuffers || !glNamedBufferStorage || !glGetNamedBufferParameteriv ||
        !glNamedBufferSubData || !glClearNamedBufferData || !glClearNamedBufferSubData ||
        !glGetIntegeri_v || !glGetInteger64i_v || !glMemoryBarrier) return;

    constexpr GLsizeiptr bytes = sizeof(Word) * heapWords;
    static_assert(bytes < 128 * 1024 * 1024);
    GLint limit = 0;
    glGetIntegerv(GL_MAX_SHADER_STORAGE_BLOCK_SIZE, &limit);
    if (limit < bytes) return;
    GLuint buffer = 0;
    glCreateBuffers(1, &buffer);
    if (!buffer) return;
    glNamedBufferStorage(buffer, bytes, nullptr, GL_DYNAMIC_STORAGE_BIT);
    GLint allocated = 0;
    glGetNamedBufferParameteriv(buffer, GL_BUFFER_SIZE, &allocated);
    if (allocated != bytes)
    {
        const auto error = glGetError();
        glDeleteBuffers(1, &buffer);
        LL_WARNS("ProjectorShadows") << "Transmission allocation unavailable, GL error " << error << LL_ENDL;
        return;
    }
    const Word zero = 0;
    glClearNamedBufferData(buffer, GL_R32UI, GL_RED_INTEGER, GL_UNSIGNED_INT, &zero);
    mStorage = buffer;
    LL_INFOS("ProjectorShadows") << "Coloured lamp transmission ready, bounded to " << bytes << " bytes" << LL_ENDL;
#else
    (void)enabled;
#endif
}

Cache::Binding::Binding(const Cache& cache) : mCache(cache.mStorage ? &cache : nullptr)
{
#if LL_WINDOWS
    if (!mCache) return;
    glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING, &mGeneric);
    glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING, binding, &mIndex);
    if (mIndex)
    {
        glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_START, binding, &mOffset);
        glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_SIZE, binding, &mSize);
    }
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, binding, cache.mStorage);
#endif
}

Cache::Binding::~Binding()
{
#if LL_WINDOWS
    if (!mCache) return;
    if (mIndex && mSize)
        glBindBufferRange(GL_SHADER_STORAGE_BUFFER, binding, mIndex, mOffset, mSize);
    else glBindBufferBase(GL_SHADER_STORAGE_BUFFER, binding, mIndex);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, mGeneric);
#endif
}

void Cache::release()
{
#if LL_WINDOWS
    if (mStorage) glDeleteBuffers(1, &mStorage);
#endif
    mStorage = 0;
    mAttempted = false;
    clear();
}

void Cache::clear()
{
    [[maybe_unused]] const bool reset = mDirectory.clear();
    mRecording = false;
    mIndex = 0;
#if LL_WINDOWS
    if (mStorage)
    {
        const Word zero = 0;
        glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
        glClearNamedBufferSubData(mStorage, GL_R32UI, 0, sizeof(Word)*(reset ? heapWords : slots),
                                  GL_RED_INTEGER, GL_UNSIGNED_INT, &zero);
    }
#endif
}

void Cache::begin(Word key, Word x, Word y)
{
    if (!mStorage) return;
    mKey = key;
    mX = x;
    mY = y;
    mRecording = true;
    mDirectory.begin(key);
    mIndex = 0;
}

Word Cache::writer()
{
#if LL_WINDOWS
    if (!mRecording || !mStorage) return 0;
    if (mIndex) return mIndex;
    const Word index = mDirectory.reserve(mKey);
    if (!index) return 0;
    // Retire old generations in the same transfer. Otherwise an evicted
    // lamp would keep its nodes until its slot happened to be reused.
    mDirectory.flush([this](Word first, Word count, const Word* owners)
    {
        glNamedBufferSubData(mStorage, sizeof(Word)*first, sizeof(Word)*count, owners);
    });
    const Word zero = 0;
    glClearNamedBufferSubData(mStorage, GL_R32UI, sizeof(Word)*(slots + index*buckets),
                              sizeof(Word)*buckets, GL_RED_INTEGER, GL_UNSIGNED_INT, &zero);
    mIndex = index;
#endif
    return mIndex;
}

void Cache::end()
{
#if LL_WINDOWS
    // A later dirty draw can recycle expired nodes. The lighting pass reads
    // the completed probe masks. Only a retired directory can be cleared.
    if (mIndex) glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT);
#endif
    mRecording = false;
    mIndex = 0;
}
}

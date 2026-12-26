// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
//
// The last value each uniform location of one program was given, so an equal upload is skipped. No GL here: the
// caller makes the call when a check returns true (LLGLSLShader). VecT holds four floats in mV.
//
// A location holds either a single value (mValues) or a short array starting at that location (mArrays, keyed by
// the array's base location, so nothing is assumed about the locations of its elements). Writing one kind forgets
// the other, because both write the same program state.
//
// Not covered (no caller reaches either today): an array write at base does not forget the single values at base + 1
// and up, and a write to an element's own location does not forget the array that holds it.

#ifndef LL_LLUNIFORMVALUECACHE_H
#define LL_LLUNIFORMVALUECACHE_H

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <vector>

template <class VecT>
struct LLUniformValueCache
{
    // the array entry points; a location written through another one of them is uploaded again
    enum class Kind : unsigned char { F1, F2, F3, F4, I1, I4, U4 };

    static constexpr unsigned MAX_ARRAY_COUNT = 4;
    static constexpr size_t   MAX_ARRAY_BYTES = MAX_ARRAY_COUNT * 4 * 4;

    struct ArrayValue
    {
        int      loc;
        Kind     kind;
        unsigned count; // 0: not valid
        std::array<unsigned char, MAX_ARRAY_BYTES> data;
    };

    std::vector<VecT>          mValues;
    std::vector<unsigned char> mValid;
    std::vector<ArrayValue>    mArrays; // a few per program

    void clear()
    {
        std::fill(mValid.begin(), mValid.end(), static_cast<unsigned char>(0));
        mArrays.clear();
    }

    void invalidate(int loc)
    {
        invalidateValue(loc);
        invalidateArray(loc);
    }

    // true: the caller must upload v
    bool checkAndSet(int loc, const VecT& v)
    {
        if (loc < 0) return false;
        const size_t idx = static_cast<size_t>(loc);
        if (idx < mValid.size() && mValid[idx])
        {
            const VecT& cur = mValues[idx];
            if (cur.mV[0] == v.mV[0] && cur.mV[1] == v.mV[1] && cur.mV[2] == v.mV[2] && cur.mV[3] == v.mV[3])
            {
                return false;
            }
        }
        else if (idx >= mValid.size())
        {
            mValues.resize(idx + 1);
            mValid.resize(idx + 1, 0);
        }
        mValues[idx] = v;
        mValid[idx] = 1;
        invalidateArray(loc);
        return true;
    }

    // An upload of count elements of bytes bytes in all, starting at loc. true: the caller must upload it.
    // Counts 2 to MAX_ARRAY_COUNT are compared bit for bit with the last upload; others are never skipped.
    bool checkAndSetArray(int loc, Kind kind, unsigned count, const void* data, size_t bytes)
    {
        if (loc < 0) return false;
        if (count < 2 || count > MAX_ARRAY_COUNT || bytes > MAX_ARRAY_BYTES)
        {
            invalidate(loc);
            return true;
        }

        ArrayValue* entry = findArray(loc);
        if (entry && entry->count == count && entry->kind == kind && std::memcmp(entry->data.data(), data, bytes) == 0)
        {
            return false;
        }
        if (!entry)
        {
            mArrays.push_back(ArrayValue{ loc, kind, 0, {} });
            entry = &mArrays.back();
        }
        entry->kind = kind;
        entry->count = count;
        std::memcpy(entry->data.data(), data, bytes);
        invalidateValue(loc);
        return true;
    }

private:
    ArrayValue* findArray(int loc)
    {
        for (ArrayValue& entry : mArrays)
        {
            if (entry.loc == loc) return &entry;
        }
        return nullptr;
    }

    void invalidateValue(int loc)
    {
        if (loc >= 0 && static_cast<size_t>(loc) < mValid.size())
        {
            mValid[static_cast<size_t>(loc)] = 0;
        }
    }

    void invalidateArray(int loc)
    {
        if (ArrayValue* entry = findArray(loc))
        {
            entry->count = 0;
        }
    }
};

#endif // LL_LLUNIFORMVALUECACHE_H

// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Include the GL types and constants first. Gl owns the context and DSA entry points.
//
// UploadRing<Gl> ring(gl, bytesPerSlot, 3, alignment, coherent);
// if (!ring.begin(completed)) { /* poll/wait for ring.blockingSerial() and retry */ }
// else {
//     auto offset = ring.push(src, bytes);  // absolute byte offset into ring.buffer()
//     ring.publish();                       // end writes before issuing any consumers
//     ... submit consumers and insert the device timeline fence ...
//     ring.seal(serial);                    // strictly increasing, nonzero fence serial
// }
//
// abort() cancels an unpublished batch. Publication commits the slot to a fence,
// even when subsequent submission is interrupted. There are no waits here.
// Drain the external timeline on the GL owner before destruction. Optional
// close(completed) checks retirement and reports unmap failure explicitly.

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <limits>
#include <stdexcept>
#include <thread>
#include <vector>

namespace render::gl46
{
template<class Gl>
class UploadRing final
{
    enum class State { idle, writing, published, closed };

    Gl& gl_;
    const std::thread::id owner_ = std::this_thread::get_id();
    const std::size_t capacity_, alignment_, stride_;
    const bool coherent_;
    std::vector<std::uint64_t> retire_;
    GLuint name_ = 0;
    std::byte* mapped_ = nullptr;
    std::size_t slot_ = 0, used_ = 0;
    std::uint64_t completed_ = 0, submitted_ = 0;
    State state_ = State::idle;

    static std::size_t stride(std::size_t bytes, std::size_t slots, std::size_t alignment)
    {
        if (!bytes || slots < 3 || !alignment)
            throw std::invalid_argument("invalid upload ring dimensions");
        const auto limit = static_cast<std::size_t>((std::numeric_limits<GLsizeiptr>::max)());
        const auto pad = (alignment - bytes % alignment) % alignment;
        if (bytes > limit / slots || pad > limit / slots - bytes)
            throw std::length_error("upload ring exceeds GLsizeiptr");
        return bytes + pad;
    }

    void owner() const
    {
        if (std::this_thread::get_id() != owner_)
            throw std::logic_error("upload ring used outside GL owner");
    }

    void expect(State state) const
    {
        owner();
        if (state_ != state)
            throw std::logic_error("invalid upload ring state");
    }

    bool release() noexcept
    {
        const bool ok = gl_.UnmapNamedBuffer(name_) != 0;
        gl_.DeleteBuffers(1, &name_);
        name_ = 0;
        mapped_ = nullptr;
        state_ = State::closed;
        return ok;
    }

public:
    UploadRing(Gl& gl, std::size_t bytesPerSlot, std::size_t slots,
               std::size_t alignment, bool coherent)
        : gl_(gl), capacity_(bytesPerSlot), alignment_(alignment),
          stride_(stride(bytesPerSlot, slots, alignment)), coherent_(coherent), retire_(slots, 0)
    {
        const auto bytes = static_cast<GLsizeiptr>(stride_ * slots);
        GLbitfield flags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT;
        if (coherent_)
            flags |= GL_MAP_COHERENT_BIT;
        gl_.CreateBuffers(1, &name_);
        if (!name_)
            throw std::runtime_error("upload buffer creation failed");
        gl_.NamedBufferStorage(name_, bytes, nullptr, flags);
        if (!coherent_)
            flags |= GL_MAP_FLUSH_EXPLICIT_BIT; // access flag only, never a storage flag
        mapped_ = static_cast<std::byte*>(gl_.MapNamedBufferRange(name_, 0, bytes, flags));
        if (!mapped_)
        {
            gl_.DeleteBuffers(1, &name_);
            throw std::runtime_error("persistent upload mapping failed");
        }
    }

    UploadRing(const UploadRing&) = delete;
    UploadRing& operator=(const UploadRing&) = delete;

    ~UploadRing() noexcept
    {
        if (name_)
        {
            if (std::this_thread::get_id() != owner_)
                std::terminate();
            release();
        }
    }

    GLuint buffer() const
    {
        owner();
        if (!name_)
            throw std::logic_error("closed upload ring");
        return name_;
    }

    bool begin(std::uint64_t completed)
    {
        expect(State::idle);
        if (completed < completed_)
            throw std::logic_error("upload completion regressed");
        completed_ = completed;
        // Slots advance only on seal, so the next slot is unused or oldest.
        if (retire_[slot_] > completed)
            return false;
        used_ = 0;
        state_ = State::writing;
        return true;
    }

    std::uint64_t blockingSerial() const
    {
        expect(State::idle);
        return retire_[slot_] > completed_ ? retire_[slot_] : 0;
    }

    std::size_t push(const void* src, std::size_t bytes)
    {
        expect(State::writing);
        if (!src || !bytes)
            throw std::invalid_argument("empty upload");
        const auto pad = (alignment_ - used_ % alignment_) % alignment_;
        const auto left = capacity_ - used_;
        if (pad > left || bytes > left - pad)
            throw std::length_error("upload slot exhausted");
        const auto offset = slot_ * stride_ + used_ + pad;
        std::memcpy(mapped_ + offset, src, bytes);
        used_ += pad + bytes;
        return offset;
    }

    void abort()
    {
        expect(State::writing);
        state_ = State::idle;
    }

    // On the 621.47 MDI wrap test a range flush alone yielded stale rows.
    // Keep uniform visibility explicit for mixed command/constant batches.
    // The consumer mask can be zero for the flush-only negative control.
    void publish(GLbitfield consumers = GL_UNIFORM_BARRIER_BIT)
    {
        expect(State::writing);
        if (!used_)
            throw std::logic_error("empty upload batch");
        if (!coherent_)
        {
            gl_.FlushMappedNamedBufferRange(name_, static_cast<GLintptr>(slot_ * stride_),
                                           static_cast<GLsizeiptr>(used_));
            if (consumers) gl_.MemoryBarrier(consumers);
        }
        state_ = State::published;
    }

    void seal(std::uint64_t serial)
    {
        expect(State::published);
        if (serial <= submitted_ || serial <= completed_)
            throw std::logic_error("upload requires a fresh timeline serial");
        submitted_ = retire_[slot_] = serial;
        slot_ = (slot_ + 1) % retire_.size();
        state_ = State::idle;
    }

    // The host will destroy a lost context. Its pointers and names must
    // never again be unmapped, polled or used by the replacement device.
    void abandonOnReset()
    {
        owner();
        name_ = 0;
        mapped_ = nullptr;
        state_ = State::closed;
    }

    bool close(std::uint64_t completed)
    {
        expect(State::idle);
        if (completed < submitted_ || completed < completed_)
            throw std::logic_error("upload ring still in flight or completion regressed");
        return release();
    }
};
}

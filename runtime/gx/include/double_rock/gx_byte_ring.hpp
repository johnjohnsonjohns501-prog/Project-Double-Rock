#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>

namespace double_rock::gx {

// Version 3.0: graphics commands on their way from the game's core to the core
// that draws. One thread writes and one thread reads; neither takes a lock.
class GxByteRing {
public:
    static constexpr std::uint32_t kBytes = 1u << 18u;
    // Bytes become visible to the reader in groups, so that the two cores do
    // not fight over one cache line for every store the game makes.
    static constexpr std::uint32_t kGroupBytes = 512u;

    bool Allocate() noexcept {
        if (!bytes_) bytes_.reset(new (std::nothrow) std::uint8_t[kBytes]);
        return bytes_ != nullptr;
    }
    // Only while neither side is running.
    void Reset() noexcept {
        written_ = 0u;
        read_seen_ = 0u;
        head_.store(0u, std::memory_order_relaxed);
        tail_.store(0u, std::memory_order_relaxed);
    }

    // Writer. False, with nothing written, when there is no room.
    bool Push(const std::uint8_t* bytes, std::uint32_t length) noexcept {
        if (kBytes - (written_ - read_seen_) < length) {
            read_seen_ = tail_.load(std::memory_order_acquire);
            if (kBytes - (written_ - read_seen_) < length) {
                Publish();
                return false;
            }
        }
        const std::uint32_t at = written_ & (kBytes - 1u);
        if (at + length <= kBytes) {
            std::uint8_t* out = bytes_.get() + at;
            if (length > 8u) std::memcpy(out, bytes, length);
            else for (std::uint32_t i = 0u; i < length; ++i) out[i] = bytes[i];
        } else {
            for (std::uint32_t i = 0u; i < length; ++i)
                bytes_[(at + i) & (kBytes - 1u)] = bytes[i];
        }
        written_ += length;
        if (written_ - head_.load(std::memory_order_relaxed) >= kGroupBytes) Publish();
        return true;
    }
    void Publish() noexcept {
        if (head_.load(std::memory_order_relaxed) != written_)
            head_.store(written_, std::memory_order_release);
    }
    std::uint32_t waiting() const noexcept {
        return written_ - tail_.load(std::memory_order_acquire);
    }

    // Reader. The next bytes in one piece; `Pop` them when done with them.
    std::uint32_t Peek(const std::uint8_t*& bytes) const noexcept {
        const std::uint32_t tail = tail_.load(std::memory_order_relaxed);
        const std::uint32_t ready = head_.load(std::memory_order_acquire) - tail;
        const std::uint32_t at = tail & (kBytes - 1u);
        bytes = bytes_.get() + at;
        return std::min(ready, kBytes - at);
    }
    // Version 7: the writer names a position, the reader goes on from there.
    std::uint32_t written() const noexcept { return written_; }
    void SkipTo(std::uint32_t position) noexcept {
        tail_.store(position, std::memory_order_release);
    }
    void Pop(std::uint32_t length) noexcept {
        tail_.store(tail_.load(std::memory_order_relaxed) + length,
                    std::memory_order_release);
    }

private:
    std::unique_ptr<std::uint8_t[]> bytes_;
    // Each side's own words on their own cache line.
    alignas(32) std::uint32_t written_{};
    std::uint32_t read_seen_{};
    alignas(32) std::atomic<std::uint32_t> head_{};
    alignas(32) std::atomic<std::uint32_t> tail_{};
};

} // namespace double_rock::gx

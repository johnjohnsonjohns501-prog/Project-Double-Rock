#pragma once

#include "double_rock/gx_fifo.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace double_rock::gx {

// Version 3.0: follows the command stream on the game's core while another
// core executes it. It finds the ends of pictures and the guest memory that
// the queued commands will still read or write, and does nothing else.
class GxStreamScanner {
public:
    struct Sink {
        void* context{};
        // The queued commands use this memory (physical address).
        void (*uses)(void* context, std::uint32_t address, std::uint32_t bytes) noexcept {};
        // A palette load. The bytes must be taken now.
        void (*palette)(void* context, std::uint32_t address, std::uint32_t bytes) noexcept {};
        // BP 0x45. `known`: every range used since the last one was reported.
        void (*draw_done)(void* context, bool known) noexcept {};
        // Display list contents, only to follow the state they change.
        GxFifoMemoryReader read{};
    };

    // Version 7: see NativeRuntimeSession::TryGxRestart.
    bool AtCommandBoundary() const noexcept {
        return !broken_ && skip_ == 0u && header_needed_ == 0u;
    }
    void Resync() noexcept {
        skip_ = header_used_ = header_needed_ = 0u;
        vertex_size_known_ = 0u;
        bp_mask_ = 0x00FFFFFFu;
        textures_changed_ = known_ = true;
        broken_ = false;
    }
    const std::array<std::uint32_t, 256>& cp() const noexcept { return cp_; }
    const std::array<std::uint32_t, 256>& bp() const noexcept { return bp_; }
    // Starts with the state of an executor that stands at a command boundary.
    void Reset(const Sink& sink, const GxFifo& executor) noexcept;
    void Feed(const std::uint8_t* bytes, std::size_t length) noexcept {
        if (skip_ >= length) {
            skip_ -= static_cast<std::uint32_t>(length);
            return;
        }
        Scan(bytes, length);
    }
    // After an invalid command the executor stops too: nothing finishes.
    bool broken() const noexcept { return broken_; }
    std::uint32_t draw_dones() const noexcept { return draw_dones_; }
    std::uint32_t draws() const noexcept { return draws_; }

private:
    void Scan(const std::uint8_t* bytes, std::size_t length) noexcept;
    void Opcode(std::uint8_t opcode) noexcept;
    void Command() noexcept;
    void Bp(std::uint32_t raw) noexcept;
    void Draw() noexcept;
    void ReportTextures() noexcept;

    Sink sink_{};
    std::array<std::uint32_t, 256> cp_{};
    std::array<std::uint32_t, 256> bp_{};
    std::array<std::uint16_t, 8> vertex_size_{};
    std::uint8_t vertex_size_known_{}; // one bit per vertex format
    std::uint8_t opcode_{};
    std::uint8_t header_used_{};
    std::uint8_t header_needed_{};
    std::array<std::uint8_t, 8> header_{};
    std::uint32_t skip_{};
    struct Copy {
        std::uint32_t address{};
        std::uint32_t stride{}; // of one row of tiles
        std::uint32_t bytes{};
    };
    std::array<Copy, 4> copies_{}; // the last copies to different textures
    std::size_t next_copy_{};
    std::uint32_t bp_mask_{0x00FFFFFFu};
    std::uint32_t draw_dones_{};
    std::uint32_t draws_{};
    std::uint32_t list_depth_{};
    bool textures_changed_{true};
    bool known_{true};
    bool broken_{};
};

} // namespace double_rock::gx

#pragma once

#include "double_rock/gx_pass.hpp"

#include <3ds.h>
#include <citro3d.h>

#include <array>
#include <cstdint>

// Version 5.0: draws recorded passes with the 3DS graphics chip. All calls must
// come from one thread, except Initialize and Shutdown while that is not running.
class GxPassC3d final : public double_rock::gx::GxPassBackend {
public:
    bool Initialize() noexcept;
    void Shutdown() noexcept;
    bool ready() const noexcept { return ready_ && !failed_; }
    // Version 7: how often the chip did not finish in time. After the second time
    // in a row it is not used any more until the next Initialize.
    std::uint32_t timeouts() const noexcept { return timeouts_; }
    bool failed() const noexcept { return failed_; }

    std::uint32_t* AtlasTile(std::uint32_t tile) noexcept override;
    void AtlasChanged(std::uint32_t tile) noexcept override;
    std::uint32_t* CreateImage(std::uint8_t id, std::uint32_t width,
                               std::uint32_t height) noexcept override;
    void ImageChanged(std::uint8_t id) noexcept override;
    bool CreateTarget(std::uint8_t id, std::uint32_t width,
                      std::uint32_t height) noexcept override;
    void Drop(std::uint8_t id) noexcept override;
    void Finish() noexcept override;
    bool Draw(const double_rock::gx::GxPass& pass) noexcept override;
    bool ReadTargetRow(std::uint8_t id, std::uint32_t row, std::uint32_t width,
                       std::uint8_t* rgba8) noexcept override;

    // Hands the finished picture to the chip, which shows it when it is done.
    // False if none was drawn.
    bool Present() noexcept;
    std::uint64_t worst_wait() const noexcept { return worst_wait_; }
    // Waits until the chip is idle, so others may use the screen.
    void Rest() noexcept;
    std::uint64_t wait_ticks() const noexcept { return wait_ticks_; }

private:
    struct Vertex {
        std::int16_t x, y, depth, one;
        float u, v;
        std::uint32_t color;
    };
    // As many as 16-bit corner numbers reach. A pass with more goes in parts.
#ifdef DR_TEST_PART
    static constexpr std::size_t kMaxQuads = DR_TEST_PART;
#else
    static constexpr std::size_t kMaxQuads = 16384u;
#endif
    // What one frame of the library has room for (it stops the program beyond):
    // commands, and entries in its queue of 32, of which a pass needs up to three.
    static constexpr std::size_t kCommandBytes = 0x80000u, kMaxBatches = 1024u, kMaxPasses = 8u;
    bool WaitForChip() noexcept; // opens a frame
    void ForceIdle() noexcept;
    bool Begin() noexcept;
    void Close() noexcept; // finishes, and leaves no frame open
    void FlushAtlas() noexcept;
    void UseBatch(const double_rock::gx::GxPassBatch& batch) noexcept;

    bool ready_{}, c3d_{}, in_frame_{}, drawn_{};
    DVLB_s* code_{};
    shaderProgram_s program_{};
    int across_{}, down_{};
    C3D_RenderTarget* screen_{};
    C3D_Tex atlas_{};
    struct Texture {
        C3D_Tex tex{};
        C3D_RenderTarget* target{};
        bool used{};
    };
    std::array<Texture, kTextures> textures_{};
    Vertex* vertices_{};
    std::uint16_t* indices_{};
    std::size_t used_quads_{}, used_batches_{}, used_passes_{};
    std::uint32_t timeouts_{}, timeouts_in_row_{}, good_frames_{};
    bool failed_{};
    std::uint32_t dirty_first_{~0u}, dirty_last_{};
    std::uint32_t* readback_{};
    std::uint8_t readback_id_{0xFFu};
    std::uint32_t readback_width_{};
    std::uint64_t wait_ticks_{}, worst_wait_{};
};

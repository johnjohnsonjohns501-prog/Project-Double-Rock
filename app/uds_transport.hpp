#pragma once

#include "double_rock/coop_link.hpp"

#include <3ds.h>

namespace double_rock::app {

// Two consoles directly, by the 3DS's own local wireless. Knows nothing of the game.
class UdsTransport final : public net::Transport {
public:
    bool Host() noexcept;            // opens a network for one more console
    bool Join() noexcept;            // one look round; false: none found, ask again
    bool Together() noexcept;        // is the other console there?
    void Close() noexcept;
    bool open() const noexcept { return open_; }
    const char* problem() const noexcept { return problem_; }
    Result result() const noexcept { return result_; }

    bool Send(const std::uint8_t* data, std::size_t size) noexcept override;
    std::size_t Receive(std::uint8_t* data, std::size_t capacity) noexcept override;

private:
    bool Start() noexcept;
    bool Failed(const char* what, Result result) noexcept;

    udsBindContext bind_{};
    const char* problem_{};
    Result result_{};
    bool ready_{}, open_{}, host_{};
};

} // namespace double_rock::app

#pragma once

#include "double_rock/udp_transport.hpp"
#include "double_rock/world_parties.hpp"
#include "pages.hpp"

namespace double_rock::app {

// What the 3DS needs before UdpTransport can work, and the pages on which players find each
// other: one list of the parties that are open now, on the same Wi-Fi and in the world.
class Online final {
public:
    net::UdpTransport line;

    // Until somebody has joined, or was joined. False: given up, everything closed.
    // `host`: before, whether to open the last party again at once; after, whose it is.
    bool FindParty(bool& host, Pages& pages) noexcept;
    void Close() noexcept;
    const char* party_name() const noexcept { return name_; }

private:
    bool Start() noexcept;
    bool AskForName() noexcept;
    bool Warn(Pages& pages) noexcept;
    bool Reach(bool host) noexcept;
    net::WorldParties world_;
    net::UdpAddress stun_[2]{}, servers_[2]{};
    void* memory_{};
    bool started_{}, asked_{}, warned_{}, internet_{};
    char name_[net::UdpTransport::kNameText]{}; // of the party
};

} // namespace double_rock::app

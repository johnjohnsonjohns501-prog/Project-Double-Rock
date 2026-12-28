#if DR_COOP
#include "uds_transport.hpp"

#include <malloc.h>
#include <cstdlib>
#include <cstring>

namespace double_rock::app {
namespace {
// One for each game, so that Mega Man 9 never finds a Mega Man 10 host.
#if DR_GAME == 9
constexpr u32 kNetworkId = 0x0D0B0940u;
constexpr char kPass[] = "double rock mega man 9 co-op 1";
#else
constexpr u32 kNetworkId = 0x0D0B1140u;
constexpr char kPass[] = "double rock mega man 10 co-op 1";
#endif
constexpr u8 kChannel = 1u;
constexpr std::size_t kScanBytes = 0x4000u;
}

bool UdsTransport::Failed(const char* what, Result result) noexcept
{
    problem_ = what;
    result_ = result;
    return false;
}

bool UdsTransport::Start() noexcept
{
    problem_ = nullptr;
    result_ = 0;
    if (ready_) return true;
    const Result result = udsInit(0x3000, nullptr); // the name from the system settings
    if (R_FAILED(result)) return Failed("WIRELESS NOT AVAILABLE", result);
    ready_ = true;
    return true;
}

bool UdsTransport::Host() noexcept
{
    if (open_ || !Start()) return open_;
    udsNetworkStruct network;
    udsGenerateDefaultNetworkStruct(&network, kNetworkId, 0, 2);
    const Result result = udsCreateNetwork(&network, kPass, sizeof(kPass), &bind_, kChannel,
                                           UDS_DEFAULT_RECVBUFSIZE);
    if (R_FAILED(result)) return Failed("COULD NOT OPEN A GAME", result);
    open_ = host_ = true;
    return true;
}

bool UdsTransport::Join() noexcept
{
    if (open_ || !Start()) return open_;
    void* const buffer = std::malloc(kScanBytes);
    if (buffer == nullptr) return Failed("NOT ENOUGH MEMORY", 0);
    std::memset(buffer, 0, kScanBytes);
    udsNetworkScanInfo* found = nullptr;
    std::size_t count = 0u;
    Result result = udsScanBeacons(buffer, kScanBytes, &found, &count, kNetworkId, 0,
                                   nullptr, false);
    std::free(buffer);
    if (R_FAILED(result)) {
        std::free(found);
        return Failed("SEARCH FAILED", result);
    }
    for (std::size_t i = 0u; i < count && !open_; ++i) {
        result = udsConnectNetwork(&found[i].network, kPass, sizeof(kPass), &bind_,
                                   UDS_BROADCAST_NETWORKNODEID, UDSCONTYPE_Client, kChannel,
                                   UDS_DEFAULT_RECVBUFSIZE);
        if (R_SUCCEEDED(result)) open_ = true, host_ = false;
        else Failed("FOUND A GAME, COULD NOT JOIN", result);
    }
    std::free(found);
    return open_;
}

bool UdsTransport::Together() noexcept
{
    udsConnectionStatus status;
    return open_ && R_SUCCEEDED(udsGetConnectionStatus(&status)) && status.total_nodes >= 2u;
}

void UdsTransport::Close() noexcept
{
    if (open_) {
        if (host_) udsDestroyNetwork();
        else udsDisconnectNetwork();
        udsUnbind(&bind_);
    }
    if (ready_) udsExit();
    open_ = ready_ = false;
}

bool UdsTransport::Send(const std::uint8_t* data, std::size_t size) noexcept
{
    return open_ && R_SUCCEEDED(udsSendTo(host_ ? UDS_BROADCAST_NETWORKNODEID
                                                : UDS_HOST_NETWORKNODEID,
                                          kChannel, UDS_SENDFLAG_Default, data, size));
}

std::size_t UdsTransport::Receive(std::uint8_t* data, std::size_t capacity) noexcept
{
    // Not udsWaitDataAvailable first: that resets its signal every time, so of two packets
    // that came together the second stayed until the next one arrived, and the two games
    // crawled behind a queue of old packets. An empty queue gives size 0 here.
    if (!open_) return 0u;
    std::size_t size = 0u;
    u16 from = 0u;
    if (R_FAILED(udsPullPacket(&bind_, data, capacity, &size, &from))) return 0u;
    return size;
}

} // namespace double_rock::app
#endif

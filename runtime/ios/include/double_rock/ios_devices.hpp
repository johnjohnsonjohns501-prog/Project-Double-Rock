#pragma once

#include "double_rock/ios_server.hpp"

#include <cstdint>
#include <string>
#include <memory>

namespace double_rock {
namespace ios {

// STM (state manager). Commands per the Wii IOS STM interface.
constexpr std::uint32_t kStmHookEvent = 0x1000u;   // eventhook: wait for an STM event
constexpr std::uint32_t kStmUnhookEvent = 0x1001u;
constexpr std::uint32_t kStmIdle = 0x3001u;        // immediate
constexpr std::uint32_t kStmWakeup = 0x3002u;      // immediate
constexpr std::uint32_t kStmVideoDimming = 0x5001u; // immediate: VIDimming

// Wii DVD Interface ioctls observed in the MM9 startup trace.
constexpr std::uint32_t kDiIoctlInquiry = 0x12u;
constexpr std::uint32_t kDiIoctlClearCoverInterrupt = 0x86u;
constexpr std::uint32_t kDiIoctlGetStatusRegister = 0x95u;
constexpr std::uint32_t kDiIoctlStopMotor = 0xE3u;
constexpr std::int32_t kDiSecurityError = 0x20;
constexpr std::int32_t kDiUnsupportedCommand = 0x80;

// Wii NAND filesystem ioctl numbers used by ISFS.
constexpr std::uint32_t kFsIoctlFormat = 1u;
constexpr std::uint32_t kFsIoctlGetStats = 2u;
constexpr std::uint32_t kFsIoctlCreateDir = 3u;
constexpr std::uint32_t kFsIoctlReadDir = 4u;
constexpr std::uint32_t kFsIoctlSetAttr = 5u;
constexpr std::uint32_t kFsIoctlGetAttr = 6u;
constexpr std::uint32_t kFsIoctlDelete = 7u;
constexpr std::uint32_t kFsIoctlRename = 8u;
constexpr std::uint32_t kFsIoctlCreateFile = 9u;
constexpr std::uint32_t kFsIoctlGetFileStats = 11u;
constexpr std::uint32_t kFsIoctlGetUsage = 12u;
constexpr std::uint32_t kFsIoctlShutdown = 13u;

// Registers /dev/stm/immediate and /dev/stm/eventhook. The immediate device
// models the observed VIDimming register operation using virtual Hollywood
// register backing; power/reset operations are not simulated. EventHook stays
// pending until a real power/reset event exists.
void RegisterStmDevices(IosServer& server);

// Adds the MM9 bootstrap IOS services:
//   /dev/di: the observed DVD inquiry, cover-clear, status, and stop-motor calls.
//   /dev/es: ES_GetTitleId (0x20) and ES_GetDataDir (0x1D) IOCTLV calls.
//   /dev/fs: ISFS metadata/usage operations and a volatile, bounded NAND model.
//   /shared2, /title, /ticket and /tmp paths: direct IOS file handles.
// The volume is deliberately volatile in this patch; persistent saves belong
// to the final storage integration milestone. No user data is fabricated.
struct NandSaveStatus {
    bool hold{};             // the owner of the session: nothing is written to the host now
    std::uint32_t loaded{};  // files and folders read at the start
    std::uint32_t stored{};  // times the save was written
    std::uint32_t failed{};  // times it could not be
    bool damaged{};          // the newest file was unreadable
};
// save_file: where the title's own data folder is kept on the host; empty
// keeps nothing.
std::shared_ptr<NandSaveStatus> RegisterMm9SystemDevices(
    IosServer& server, std::uint64_t title_id,
    const std::string& save_file = std::string());

} // namespace ios
} // namespace double_rock

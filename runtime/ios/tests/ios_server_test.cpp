#include "double_rock/ios_devices.hpp"
#include "double_rock/ios_server.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>

using namespace double_rock;
using namespace double_rock::ios;
using double_rock::runtime::GuestMemory;
using double_rock::runtime::RegionKind;

namespace {
int failures = 0;
void Check(bool ok, const char* name) {
    if (ok) std::cout << "[PASS] " << name << '\n';
    else { std::cerr << "[FAIL] " << name << '\n'; ++failures; }
}

constexpr std::uint32_t kPpcMsg = 0xCD000000u, kPpcCtrl = 0xCD000004u, kArmMsg = 0xCD000008u;
constexpr std::uint32_t kIrqFlag = 0xCD000030u, kIrqMask = 0xCD000034u;
constexpr std::uint32_t kX1 = 1, kY2 = 2, kY1 = 4, kIY1 = 0x10, kIY2 = 0x20;
constexpr std::uint32_t kReq = 0x13FC0020u;            // physical request buffer
constexpr std::uint32_t kReqV = 0x93FC0020u;           // same, as guest virtual
constexpr std::uint32_t kPath = 0x13FC0200u;

bool MakeMemory(GuestMemory& m) {
    std::string e;
    return m.MapAddressWindow(0x90000000u, 0x04000000u, RegionKind::Ram, e) &&
           m.MapAddressWindow(0x80000000u, 0x01800000u, RegionKind::Ram, e) &&
           m.MapRegion(0xCC003000u, 0x100u, RegionKind::Mmio, e) &&
           m.MapRegion(0xCD000000u, 0x400u, RegionKind::Mmio, e) &&
           m.MapRegion(0xCD006000u, 0x40u, RegionKind::Mmio, e);
}

std::uint32_t R(GuestMemory& m, std::uint32_t a) { std::uint32_t v = 0; m.Read32(a, v); return v; }

// Plays the SDK side: publish a request and send X1 with both interrupt enables.
void GuestSend(GuestMemory& m, std::uint32_t cmd, std::uint32_t fd, const std::uint32_t (&args)[5]) {
    m.Write32(kReqV + 0, cmd); m.Write32(kReqV + 4, 0); m.Write32(kReqV + 8, fd);
    for (int i = 0; i < 5; ++i) m.Write32(kReqV + 12 + i * 4, args[i]);
    m.Write32(kPpcMsg, kReq);
    m.Write32(kPpcCtrl, kX1 | kIY1 | kIY2);
}
// Plays the SDK ISR: ack Y2 (W1C) and clear IRQ30.
void GuestAckY2(GuestMemory& m) { m.Write32(kPpcCtrl, (R(m, kPpcCtrl) & 0x30u) | kY2); m.Write32(kIrqFlag, 1u << 30); }
void GuestAckY1(GuestMemory& m) { m.Write32(kPpcCtrl, (R(m, kPpcCtrl) & 0x30u) | kY1); m.Write32(kIrqFlag, 1u << 30); }

void WriteString(GuestMemory& m, std::uint32_t virt, const char* s) {
    for (std::size_t i = 0;; ++i) { m.Write8(virt + static_cast<std::uint32_t>(i), static_cast<std::uint8_t>(s[i])); if (!s[i]) break; }
}

void WriteBytes(GuestMemory& m, std::uint32_t virt, const std::uint8_t* bytes,
                std::size_t length) {
    for (std::size_t i = 0; i < length; ++i)
        m.Write8(virt + static_cast<std::uint32_t>(i), bytes[i]);
}

std::string ReadString(GuestMemory& m, std::uint32_t virt, std::size_t limit) {
    std::string result;
    for (std::size_t i = 0; i < limit; ++i) {
        std::uint8_t value = 0;
        if (!m.Read8(virt + static_cast<std::uint32_t>(i), value) || value == 0u) break;
        result.push_back(static_cast<char>(value));
    }
    return result;
}

std::string DecodeWiiSettingTxt(GuestMemory& memory, std::uint32_t address) {
    std::uint32_t key = 0x73B5DBFAu;
    std::string decoded;
    for (std::size_t i = 0u; i < 256u; ++i) {
        std::uint8_t encrypted = 0u;
        if (!memory.Read8(address + static_cast<std::uint32_t>(i), encrypted))
            return {};
        const char value = static_cast<char>(encrypted ^ static_cast<std::uint8_t>(key));
        key = (key << 1u) | (key >> 31u);
        if (value == '\0') break;
        if (value != '\r') decoded.push_back(value);
    }
    return decoded;
}

// Drives one request to completion; returns the reply result word.
std::int32_t RoundTrip(GuestMemory& m, IosServer& s, std::uint32_t cmd, std::uint32_t fd,
                       const std::uint32_t (&args)[5], bool* got_reply = nullptr) {
    GuestSend(m, cmd, fd, args);
    s.Service(m);                 // claim + ack
    GuestAckY2(m);
    s.Service(m);                 // publish reply
    const bool replied = (R(m, kPpcCtrl) & kY1) != 0u;
    if (got_reply) *got_reply = replied;
    const std::int32_t result = static_cast<std::int32_t>(R(m, kReqV + 4));
    if (replied) GuestAckY1(m);
    return result;
}
} // namespace

int main() {
    GuestMemory mem;
    Check(MakeMemory(mem), "maps MEM1/MEM2/Hollywood IPC test memory");
    mem.Write32(kIrqMask, 1u << 30);
    mem.Write32(0xCC003004u, 0x4000u); // PI mask: HW/IPC source

    IosServer server;
    RegisterStmDevices(server);
    RegisterMm9SystemDevices(server, 0x0001000157523945ull);

    // --- protocol: request, ack, reply ordering -------------------------------
    WriteString(mem, 0x93FC0200u, "/dev/stm/immediate");
    GuestSend(mem, 1, 0, {kPath, 0, 0, 0, 0});
    Check(server.Service(mem), "Service claims a request after the guest writes X1");
    const std::uint32_t ctrl = R(mem, kPpcCtrl);
    Check((ctrl & kX1) == 0u && (ctrl & kY2) != 0u, "X1 cleared and Y2 (acknowledge) set after claim");
    Check((R(mem, kIrqFlag) & (1u << 30)) != 0u, "IRQ30 latched for the acknowledge (IY2 enabled)");
    Check(mem.WiiIpcInterruptPending(), "acknowledge makes the PPC external interrupt pending");
    Check((ctrl & kY1) == 0u, "no reply is published before the guest consumes the acknowledge");
    Check(!server.Service(mem), "Service does not publish a reply while Y2/IRQ30 are unacknowledged");
    GuestAckY2(mem);
    Check(server.Service(mem), "reply is published once the acknowledge is consumed");
    Check((R(mem, kPpcCtrl) & kY1) != 0u && R(mem, kArmMsg) == kReq,
          "Y1 set and ARMMSG carries the request's physical address");
    Check(R(mem, kReqV + 0) == 8u, "reply word0 is IPC_REPLY (8)");
    Check(R(mem, kReqV + 4) == 0u, "OPEN of /dev/stm/immediate returns fd 0");
    Check(R(mem, kReqV + 8) == 1u, "reply word2 carries the original command (OPEN)");
    Check(R(mem, kReqV + 12) == kPath, "reply leaves argument words intact for the SDK ISR");
    GuestAckY1(mem);

    // --- unknown device is an error, never fake success -----------------------
    WriteString(mem, 0x93FC0200u, "/dev/not/real");
    bool got = false;
    std::int32_t r = RoundTrip(mem, server, 1, 0, {kPath, 0, 0, 0, 0}, &got);
    Check(got && r == kIosENoEnt, "opening an unknown device fails with ENOENT");
    Check(server.stats().unhandled_open_paths.size() == 1u &&
          server.stats().unhandled_open_paths[0] == "/dev/not/real",
          "unknown open path is recorded for diagnostics");

    // --- stm devices ---------------------------------------------------------
    WriteString(mem, 0x93FC0200u, "/dev/stm/eventhook");
    r = RoundTrip(mem, server, 1, 0, {kPath, 0, 0, 0, 0});
    Check(r == 1, "second open gets the next fd (1) for /dev/stm/eventhook");

    r = RoundTrip(mem, server, 6, 0, {kStmIdle, 0, 0, 0, 0});
    Check(r == kIosOk, "STM idle ioctl on /dev/stm/immediate succeeds");

    // STM_VIDimming updates the three Hollywood registers through a masked
    // write and returns their original values plus per-register change flags.
    constexpr std::uint32_t kStmInput = 0x13FC1400u;
    constexpr std::uint32_t kStmOutput = 0x13FC1420u;
    const std::array<std::uint32_t, 7u> stm_input{{
        0x0000000Au, 0x00008000u, 0x00F00000u, 0u,
        0xFFFFFFF0u, 0xFFFF00FFu, 0xFF00FFFFu}};
    mem.Write32(0xCD00001Cu, 0xA5A5A5A5u);
    mem.Write32(0xCD000020u, 0x11223344u);
    mem.Write32(0xCD000028u, 0xFF00FF00u);
    for (std::size_t i = 0u; i < stm_input.size(); ++i)
        mem.Write32(0x93FC1400u + static_cast<std::uint32_t>(i * 4u), stm_input[i]);
    r = RoundTrip(mem, server, 6, 0,
                  {kStmVideoDimming, kStmInput, 0x20u, kStmOutput, 0x20u});
    Check(r == kIosOk && R(mem, 0x93FC1420u) == 0xA5A5A5A5u &&
          R(mem, 0x93FC1424u) == 0x11223344u &&
          R(mem, 0x93FC1428u) == 0xFF00FF00u &&
          R(mem, 0x93FC142Cu) == 7u,
          "STM VIDimming returns original Hollywood registers and mask flags");
    Check(R(mem, 0xCD00001Cu) == 0xA5A5A5AAu &&
          R(mem, 0xCD000020u) == 0x11228044u &&
          R(mem, 0xCD000028u) == 0xFFF0FF00u,
          "STM VIDimming applies set bits only where masks are clear");
    r = RoundTrip(mem, server, 6, 0, {0x2003u, 0, 0, 0, 0});
    Check(r == kIosEInvalid, "STM shutdown ioctl is rejected, not faked");

    // eventhook ioctl stays pending: no reply is published.
    GuestSend(mem, 6, 1, {kStmHookEvent, 0x13FC1000u, 0x20, 0x13FC1100u, 0x20});
    server.Service(mem);
    GuestAckY2(mem);
    server.Service(mem);
    Check((R(mem, kPpcCtrl) & kY1) == 0u && server.stats().pending_requests == 1u,
          "STM eventhook ioctl is acknowledged but left pending (no reply)");
    Check(server.CompletePending(kReq, 0), "a pending request can be completed later");
    server.Service(mem);
    Check((R(mem, kPpcCtrl) & kY1) != 0u && R(mem, kReqV + 4) == 0u,
          "completing a pending request publishes its reply");
    GuestAckY1(mem);

    // --- bad descriptors and close -------------------------------------------
    r = RoundTrip(mem, server, 6, 99, {kStmIdle, 0, 0, 0, 0});
    Check(r == kIosEInvalid, "ioctl on an unopened fd fails with EINVAL");
    r = RoundTrip(mem, server, 2, 0, {0, 0, 0, 0, 0});
    Check(r == kIosOk && server.open_descriptor_count() == 1u, "close releases the descriptor");
    r = RoundTrip(mem, server, 6, 0, {kStmIdle, 0, 0, 0, 0});
    Check(r == kIosEInvalid, "closed fd is no longer valid");

    // --- trace for bring-up ---------------------------------------------------
    bool saw_open = false;
    for (const std::string& t : server.stats().trace) if (t == "OPEN /dev/stm/immediate") saw_open = true;
    Check(saw_open, "request trace records opened device paths");

    // --- MM9 ES title identity and data-directory bootstrap ------------------
    WriteString(mem, 0x93FC0200u, "/dev/es");
    r = RoundTrip(mem, server, 1, 0, {kPath, 0, 0, 0, 0});
    Check(r == 2, "MM9 /dev/es opens after the existing STM descriptors");
    constexpr std::uint32_t kVectorTable = 0x13FC0300u;
    constexpr std::uint32_t kEsOutput = 0x13FC0400u;
    mem.Write32(0x93FC0300u, kEsOutput);
    mem.Write32(0x93FC0304u, 8u);
    r = RoundTrip(mem, server, 7, 2, {0x20u, 0u, 1u, kVectorTable, 0u});
    Check(r == 0 && R(mem, 0x93FC0400u) == 0x00010001u &&
          R(mem, 0x93FC0404u) == 0x57523945u,
          "ES_GetTitleId returns the verified MM9 base-title identifier");

    constexpr std::uint32_t kTitleIdInput = 0x13FC0500u;
    constexpr std::uint32_t kDataDirOutput = 0x13FC0600u;
    mem.Write32(0x93FC0500u, 0x00010001u);
    mem.Write32(0x93FC0504u, 0x57523945u);
    mem.Write32(0x93FC0300u, kTitleIdInput);
    mem.Write32(0x93FC0304u, 8u);
    mem.Write32(0x93FC0308u, kDataDirOutput);
    mem.Write32(0x93FC030Cu, 30u);
    r = RoundTrip(mem, server, 7, 2, {0x1Du, 1u, 1u, kVectorTable, 0u});
    Check(r == 0 && ReadString(mem, 0x93FC0600u, 30u) ==
          "/title/00010001/57523945/data",
          "ES_GetDataDir returns the verified MM9 title data directory");

    // --- MM9 virtual NAND bootstrap and direct IOS file handles --------------
    WriteString(mem, 0x93FC0200u, "/dev/fs");
    r = RoundTrip(mem, server, 1, 0, {kPath, 0, 0, 0, 0});
    Check(r == 3, "MM9 /dev/fs opens for ISFS initialization");
    r = RoundTrip(mem, server, 6, 3, {kFsIoctlGetStats, 0u, 0u,
                                      0x13FC0700u, 28u});
    Check(r == 0 && R(mem, 0x93FC0700u) == 0x4000u,
          "ISFS GetStats reports the configured virtual NAND cluster size");

    std::array<std::uint8_t, 76> create_file{};
    const char* test_path = "/shared2/sys/DR_TEST.DAT";
    std::memcpy(create_file.data() + 6u, test_path, std::strlen(test_path) + 1u);
    create_file[70] = 3u;
    create_file[71] = 3u;
    create_file[72] = 1u;
    WriteBytes(mem, 0x93FC0800u, create_file.data(), create_file.size());
    r = RoundTrip(mem, server, 6, 3, {kFsIoctlCreateFile, 0x13FC0800u,
                                      static_cast<std::uint32_t>(create_file.size()), 0u, 0u});
    Check(r == 0, "ISFS CreateFile creates a file in the mounted virtual NAND");

    WriteString(mem, 0x93FC0900u, test_path);
    r = RoundTrip(mem, server, 1, 0, {0x13FC0900u, 3u, 0u, 0u, 0u});
    Check(r == 4, "IOS_Open resolves an existing NAND file path to a file handle");
    constexpr std::uint32_t kFileBuffer = 0x93FC0A00u;
    const std::uint8_t payload[] = {'M', 'M', '9', 'O', 'K'};
    WriteBytes(mem, kFileBuffer, payload, sizeof(payload));
    r = RoundTrip(mem, server, 4, 4, {0x13FC0A00u,
                                      static_cast<std::uint32_t>(sizeof(payload)), 0u, 0u, 0u});
    Check(r == static_cast<std::int32_t>(sizeof(payload)),
          "NAND file handle writes guest bytes and advances its file position");
    r = RoundTrip(mem, server, 5, 4, {0u, 0u, 0u, 0u, 0u});
    Check(r == 0, "NAND file handle seeks back to the beginning");
    r = RoundTrip(mem, server, 3, 4, {0x13FC0B00u,
                                      static_cast<std::uint32_t>(sizeof(payload)), 0u, 0u, 0u});
    Check(r == static_cast<std::int32_t>(sizeof(payload)) &&
          ReadString(mem, 0x93FC0B00u, sizeof(payload)) == "MM9OK",
          "NAND file handle reads back the exact guest-written bytes");
    r = RoundTrip(mem, server, 2, 4, {0u, 0u, 0u, 0u, 0u});
    Check(r == 0, "NAND file handle closes cleanly");

    // The MM9 boot trace explicitly opens these two Wii system settings files.
    // Provide valid virtual NAND objects instead of returning ENOENT.
    WriteString(mem, 0x93FC0900u, "/shared2/sys/SYSCONF");
    r = RoundTrip(mem, server, 1, 0, {0x13FC0900u, 1u, 0u, 0u, 0u});
    Check(r == 5, "IOS_Open resolves the virtual Wii SYSCONF file");
    r = RoundTrip(mem, server, 3, 5, {0x10002000u, 0x4000u, 0u, 0u, 0u});
    std::uint32_t sysconf_magic = 0u;
    Check(r == 0x4000 && mem.Read32(0x90002000u, sysconf_magic) &&
          sysconf_magic == 0x53437630u,
          "SYSCONF reads as a 16 KiB big-endian SCv0 image");
    r = RoundTrip(mem, server, 2, 5, {0u, 0u, 0u, 0u, 0u});
    Check(r == 0, "virtual SYSCONF file closes cleanly");

    WriteString(mem, 0x93FC0900u,
                "/title/00000001/00000002/data/setting.txt");
    r = RoundTrip(mem, server, 1, 0, {0x13FC0900u, 1u, 0u, 0u, 0u});
    Check(r == 6, "IOS_Open resolves the virtual Wii setting.txt file");
    r = RoundTrip(mem, server, 3, 6, {0x10002000u, 256u, 0u, 0u, 0u});
    const std::string decoded_settings = DecodeWiiSettingTxt(mem, 0x90002000u);
    Check(r == 256 && decoded_settings.find("AREA=USA\n") != std::string::npos &&
          decoded_settings.find("VIDEO=NTSC\n") != std::string::npos &&
          decoded_settings.find("GAME=US\n") != std::string::npos,
          "setting.txt contains a valid 256-byte encrypted virtual US-region identity");
    r = RoundTrip(mem, server, 2, 6, {0u, 0u, 0u, 0u, 0u});
    Check(r == 0, "virtual setting.txt file closes cleanly");

    // ReadDir supports the documented count-only and names-plus-count forms.
    WriteString(mem, 0x93FC0900u, "/shared2/sys");
    mem.Write32(0x93FC0300u, 0x13FC0900u);
    mem.Write32(0x93FC0304u, 64u);
    mem.Write32(0x93FC0308u, 0x13FC0C00u);
    mem.Write32(0x93FC030Cu, 4u);
    r = RoundTrip(mem, server, 7, 3, {kFsIoctlReadDir, 1u, 1u, kVectorTable, 0u});
    Check(r == 0 && R(mem, 0x93FC0C00u) >= 1u,
          "ISFS ReadDir count-only IOCTLV returns the directory entry count");

    mem.Write32(0x93FC0300u, 0x13FC0900u);
    mem.Write32(0x93FC0304u, 64u);
    mem.Write32(0x93FC0308u, 0x13FC0D00u);
    mem.Write32(0x93FC030Cu, 4u);
    mem.Write32(0x93FC0D00u, 4u); // maximum number of directory names
    mem.Write32(0x93FC0310u, 0x13FC0E00u);
    mem.Write32(0x93FC0314u, 4u * 13u);
    mem.Write32(0x93FC0318u, 0x13FC0F00u);
    mem.Write32(0x93FC031Cu, 4u);
    r = RoundTrip(mem, server, 7, 3, {kFsIoctlReadDir, 2u, 2u, kVectorTable, 0u});
    Check(r == 0 && R(mem, 0x93FC0F00u) >= 1u &&
          ReadString(mem, 0x93FC0E00u, 13u) == "DR_TEST.DAT",
          "ISFS ReadDir returns directory names and the written entry count");

    // Format remains intentionally blocked; this patch must never erase NAND.
    r = RoundTrip(mem, server, 6, 3, {kFsIoctlFormat, 0u, 0u, 0u, 0u});
    Check(r == -102, "ISFS Format is denied rather than erasing guest storage");

    r = RoundTrip(mem, server, 6, 3, {kFsIoctlShutdown, 0u, 0u, 0u, 0u});
    Check(r == 0, "ISFS Shutdown completes the shutdown request successfully");
    r = RoundTrip(mem, server, 6, 3, {kFsIoctlGetStats, 0u, 0u,
                                      0x13FC0700u, 28u});
    Check(r == -119, "ISFS rejects subsequent requests after shutdown");

    // --- verified DVD Interface bootstrap command ---------------------------
    WriteString(mem, 0x93FC0200u, "/dev/di");
    r = RoundTrip(mem, server, 1, 0, {kPath, 0, 0, 0, 0});
    Check(r == 7, "MM9 /dev/di opens after the virtual settings file handles");

    constexpr std::uint32_t kDiCommandPhysical = 0x13FC1200u;
    constexpr std::uint32_t kDiCommandVirtual = 0x93FC1200u;
    std::array<std::uint8_t, 0x20u> di_command{};

    // DVDLowInquiry returns the documented virtual Wii-drive descriptor.
    di_command[0] = static_cast<std::uint8_t>(kDiIoctlInquiry);
    WriteBytes(mem, kDiCommandVirtual, di_command.data(), di_command.size());
    r = RoundTrip(mem, server, 6, 7,
                  {kDiIoctlInquiry, kDiCommandPhysical, 0x20u, 0x13FC1300u, 0x20u});
    Check(r == 1 && R(mem, 0x93FC1300u) == 0x00000002u &&
          R(mem, 0x93FC1304u) == 0x20060526u &&
          R(mem, 0x93FC1308u) == 0x41000000u &&
          R(mem, 0x93FC130Cu) == 0u,
          "DVDLowInquiry returns the stable virtual drive profile");

    // DVDLowGetStatusRegister copies DISR to a four-byte output buffer.
    di_command.fill(0u);
    di_command[0] = static_cast<std::uint8_t>(kDiIoctlGetStatusRegister);
    WriteBytes(mem, kDiCommandVirtual, di_command.data(), di_command.size());
    mem.Write32(0xCD006000u, 0xA5A50004u);
    r = RoundTrip(mem, server, 6, 7,
                  {kDiIoctlGetStatusRegister, kDiCommandPhysical, 0x20u,
                   0x13FC1340u, 4u});
    Check(r == 1 && R(mem, 0x93FC1340u) == 0xA5A50004u,
          "DVDLowGetStatusRegister returns the emulated DISR value");

    // DVDLowStopMotor composes the drive command from the documented flag
    // bytes and returns the current DI immediate-data register.
    di_command.fill(0u);
    di_command[0] = static_cast<std::uint8_t>(kDiIoctlStopMotor);
    di_command[7] = 1u;  // eject
    WriteBytes(mem, kDiCommandVirtual, di_command.data(), di_command.size());
    mem.Write32(0xCD006020u, 0xC0FFEE01u);
    r = RoundTrip(mem, server, 6, 7,
                  {kDiIoctlStopMotor, kDiCommandPhysical, 0x20u,
                   0x13FC1380u, 4u});
    Check(r == 1 && R(mem, 0x93FC1380u) == 0xC0FFEE01u &&
          R(mem, 0xCD006008u) == 0xE3020000u &&
          R(mem, 0xCD00600Cu) == 0u,
          "DVDLowStopMotor returns DIIMMBUF and programs eject command fields");

    di_command.fill(0u);
    di_command[0] = static_cast<std::uint8_t>(kDiIoctlClearCoverInterrupt);
    WriteBytes(mem, kDiCommandVirtual, di_command.data(), di_command.size());
    mem.Write32(0xCD006004u, 0x00000007u);
    mem.Write32(0xCD006018u, 0x00000024u); // DILENGTH must not be changed.
    std::int32_t direct_di_result = kIosEIo;
    const bool direct_di_invoked = server.InvokeMm9DiClearCoverInterrupt(
        mem, 7, kDiCommandPhysical, direct_di_result);
    Check(direct_di_invoked && direct_di_result == 1 &&
          R(mem, 0xCD006004u) == 0x00000003u,
          "MM9 async DVD completion invokes the real /dev/di 0x86 handler");
    mem.Write32(0xCD006004u, 0x00000007u);
    r = RoundTrip(mem, server, 6, 7,
                  {kDiIoctlClearCoverInterrupt, kDiCommandPhysical, 0x20u, 0u, 0u});
    Check(r == 1 && R(mem, 0xCD006004u) == 0x00000003u &&
          R(mem, 0xCD006018u) == 0x00000024u,
          "DVDLowClearCoverInterrupt clears DICVR bit 2 at +0x04 without changing DILENGTH at +0x18");
    r = RoundTrip(mem, server, 6, 7,
                  {kDiIoctlClearCoverInterrupt, kDiCommandPhysical, 0x20u, 0u, 0u});
    Check(r == 1, "repeated asynchronous 0x86 requests receive completion replies");
    di_command.fill(0u);
    di_command[0] = static_cast<std::uint8_t>(kDiIoctlGetStatusRegister);
    WriteBytes(mem, kDiCommandVirtual, di_command.data(), di_command.size());
    r = RoundTrip(mem, server, 6, 7,
                  {kDiIoctlGetStatusRegister, kDiCommandPhysical, 0x20u,
                   0x13FC1340u, 2u});
    Check(r == kDiSecurityError,
          "DVDLowGetStatusRegister rejects an undersized result buffer");
    r = RoundTrip(mem, server, 6, 7,
                  {0x85u, kDiCommandPhysical, 0x20u, 0u, 0u});
    Check(r == kDiUnsupportedCommand, "unimplemented DI commands are rejected, not faked");
    r = RoundTrip(mem, server, 6, 7,
                  {kDiIoctlClearCoverInterrupt, kDiCommandPhysical, 0x1Cu, 0u, 0u});
    Check(r == kDiUnsupportedCommand, "DI rejects a non-0x20-byte command structure");
    di_command[0] = 0x85u;
    WriteBytes(mem, kDiCommandVirtual, di_command.data(), di_command.size());
    r = RoundTrip(mem, server, 6, 7,
                  {kDiIoctlClearCoverInterrupt, kDiCommandPhysical, 0x20u, 0u, 0u});
    Check(r == kDiUnsupportedCommand, "DI rejects an IOCTL whose command block opcode does not match");
    di_command[0] = static_cast<std::uint8_t>(kDiIoctlClearCoverInterrupt);
    WriteBytes(mem, kDiCommandVirtual, di_command.data(), di_command.size());
    r = RoundTrip(mem, server, 6, 7,
                  {kDiIoctlClearCoverInterrupt, kDiCommandPhysical + 1u, 0x20u, 0u, 0u});
    Check(r == kDiUnsupportedCommand, "DI rejects an unaligned command structure");
    r = RoundTrip(mem, server, 6, 7,
                  {kDiIoctlClearCoverInterrupt, 0x1BFC1200u, 0x20u, 0u, 0u});
    Check(r == -1, "DI reports an invalid guest command pointer");
    r = RoundTrip(mem, server, 2, 7, {0u, 0u, 0u, 0u, 0u});
    Check(r == 0, "MM9 /dev/di closes cleanly");

    if (failures != 0) { std::cerr << failures << " failure(s)\n"; return 1; }
    std::cout << "IOS server tests passed\n";
    // --- DR-152: saves survive a restart -------------------------------------
    {
        const std::string save = "ios_save_test.sav";
        const auto clean = [&] {
            for (const char* end : {"", ".bak", ".new", ".damaged"})
                std::remove((save + end).c_str());
        };
        clean();
        const char* const path = "/title/00010001/57525845/data/save.bin";
        // Opens (creating it if asked), then writes or reads one word.
        const auto use = [&](std::uint32_t write, NandSaveStatus& status) {
            GuestMemory ram;
            MakeMemory(ram);
            ram.Write32(kIrqMask, 1u << 30);
            ram.Write32(0xCC003004u, 0x4000u);
            IosServer ios;
            const auto saved = RegisterMm9SystemDevices(ios, 0x0001000157525845ull, save);
            WriteString(ram, 0x93FC0200u, "/dev/fs");
            const std::int32_t fs = RoundTrip(ram, ios, 1, 0, {kPath, 0, 0, 0, 0});
            if (write != 0u) {
                std::array<std::uint8_t, 76> create{};
                std::memcpy(create.data() + 6u, path, std::strlen(path) + 1u);
                create[70] = create[71] = 3u;
                WriteBytes(ram, 0x93FC0800u, create.data(), create.size());
                (void)RoundTrip(ram, ios, 6, fs, {kFsIoctlCreateFile, 0x13FC0800u, 76u, 0u, 0u});
            }
            WriteString(ram, 0x93FC0200u, path);
            const std::int32_t fd = RoundTrip(ram, ios, 1, 0, {kPath, 3u, 0, 0, 0});
            std::uint32_t value = 0u;
            if (fd >= 0) {
                ram.Write32(0x93FC0900u, write);
                (void)RoundTrip(ram, ios, write != 0u ? 4 : 3, fd,
                                {0x13FC0900u, 4u, 0u, 0u, 0u});
                value = R(ram, 0x93FC0900u);
                (void)RoundTrip(ram, ios, 2, fd, {0, 0, 0, 0, 0});
            }
            status = *saved;
            return value;
        };
        NandSaveStatus status;
        Check(use(0u, status) == 0u && status.loaded == 0u && status.stored == 0u,
              "without a save file the title starts with no save");
        Check(use(0x11112222u, status) == 0x11112222u && status.stored != 0u &&
              status.failed == 0u, "closing a save writes it to the host");
        Check(use(0u, status) == 0x11112222u && status.loaded == 1u &&
              status.stored == 0u, "the save is there after a restart");
        (void)use(0x33334444u, status);
        Check(use(0u, status) == 0x33334444u, "a newer save replaces it");
        // 6.0: the games write a copy in /tmp and move it over the old save.
        const auto replace = [&](bool open) {
            GuestMemory ram;
            MakeMemory(ram);
            ram.Write32(kIrqMask, 1u << 30);
            ram.Write32(0xCC003004u, 0x4000u);
            IosServer ios;
            (void)RegisterMm9SystemDevices(ios, 0x0001000157525845ull, save);
            WriteString(ram, 0x93FC0200u, "/dev/fs");
            const std::int32_t fs = RoundTrip(ram, ios, 1, 0, {kPath, 0, 0, 0, 0});
            const char* const copy = "/tmp/save.bin";
            std::array<std::uint8_t, 76> create{};
            std::memcpy(create.data() + 6u, copy, std::strlen(copy) + 1u);
            create[70] = create[71] = 3u;
            WriteBytes(ram, 0x93FC0800u, create.data(), create.size());
            (void)RoundTrip(ram, ios, 6, fs, {kFsIoctlCreateFile, 0x13FC0800u, 76u, 0u, 0u});
            WriteString(ram, 0x93FC0200u, copy);
            const std::int32_t fd = RoundTrip(ram, ios, 1, 0, {kPath, 3u, 0, 0, 0});
            ram.Write32(0x93FC0900u, 0x55556666u);
            (void)RoundTrip(ram, ios, 4, fd, {0x13FC0900u, 4u, 0u, 0u, 0u});
            (void)RoundTrip(ram, ios, 2, fd, {0, 0, 0, 0, 0});
            WriteString(ram, 0x93FC0200u, path);
            if (open) (void)RoundTrip(ram, ios, 1, 0, {kPath, 1u, 0, 0, 0});
            std::array<std::uint8_t, 128> names{};
            std::memcpy(names.data(), copy, std::strlen(copy));
            std::memcpy(names.data() + 64u, path, std::strlen(path));
            WriteBytes(ram, 0x93FC0800u, names.data(), names.size());
            return RoundTrip(ram, ios, 6, fs, {kFsIoctlRename, 0x13FC0800u, 128u, 0u, 0u});
        };
        Check(replace(true) < 0 && use(0u, status) == 0x33334444u,
              "a save that is still open is not replaced");
        Check(replace(false) == 0 && use(0u, status) == 0x55556666u,
              "a file moved over an existing save takes its place");
        (void)use(0x11112222u, status);
        (void)use(0x33334444u, status);
        if (std::FILE* file = std::fopen(save.c_str(), "r+b")) {
            std::fseek(file, 30, SEEK_SET);
            std::fputc(0x5A, file);
            std::fclose(file);
        }
        const std::uint32_t recovered = use(0u, status);
        Check(status.damaged && status.loaded == 1u && recovered == 0x11112222u,
              "a damaged save is set aside and the backup is used");
        clean();
        IosServer ios;
        Check(RegisterMm9SystemDevices(ios, 0x0001000157525845ull)->loaded == 0u,
              "without a save path nothing is kept");
    }

    return 0;
}

#include "double_rock/dol_image.hpp"
#include "double_rock/guest_memory.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <thread>
#include <memory>
#include <atomic>
#include <cstdio>
#include <string>
#include <vector>

namespace {
void PutBE32(std::vector<std::uint8_t>& b, std::size_t at, std::uint32_t v)
{
    b[at] = static_cast<std::uint8_t>(v >> 24);
    b[at + 1] = static_cast<std::uint8_t>(v >> 16);
    b[at + 2] = static_cast<std::uint8_t>(v >> 8);
    b[at + 3] = static_cast<std::uint8_t>(v);
}

std::vector<std::uint8_t> ValidDol()
{
    std::vector<std::uint8_t> b(0x114, 0);
    PutBE32(b, 0x00, 0x100);
    PutBE32(b, 0x1C, 0x108);
    PutBE32(b, 0x48, 0x80004000);
    PutBE32(b, 0x64, 0x80005000);
    PutBE32(b, 0x90, 8);
    PutBE32(b, 0xAC, 12);
    PutBE32(b, 0xD8, 0x80006000);
    PutBE32(b, 0xDC, 0x100);
    PutBE32(b, 0xE0, 0x80004000);
    for (unsigned i = 0; i < 8; ++i) b[0x100 + i] = static_cast<std::uint8_t>(i + 1);
    for (unsigned i = 0; i < 12; ++i) b[0x108 + i] = static_cast<std::uint8_t>(0xA0 + i);
    return b;
}

struct GpFifoCapture {
    std::array<std::uint8_t, 16> bytes{};
    std::size_t count{};
};

void CaptureGpFifo(void* context, const std::uint8_t* bytes,
                   std::size_t length) noexcept
{
    auto* capture = static_cast<GpFifoCapture*>(context);
    if (capture == nullptr || bytes == nullptr ||
        length > capture->bytes.size() - capture->count)
        return;
    for (std::size_t i = 0; i < length; ++i)
        capture->bytes[capture->count++] = bytes[i];
}

int failures = 0;
void Check(bool ok, const char* label)
{
    std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", label);
    if (!ok) ++failures;
}
} // namespace

int main()
{
    std::string error;
    auto dol_bytes = ValidDol();
    double_rock::dol::Image image;
    Check(double_rock::dol::Parse(dol_bytes.data(), dol_bytes.size(), image, error),
          "parses DOL fixture before mapping");

    double_rock::runtime::GuestMemory memory;
    Check(memory.MapDol(dol_bytes.data(), dol_bytes.size(), image, error),
          "maps text, data, and BSS atomically");
    Check(memory.regions().size() == 3, "creates three sparse guest regions");

    std::uint32_t word = 0;
    Check(memory.Read32(0x80004000, word) && word == 0x01020304,
          "reads guest words in PowerPC big-endian order");
    std::uint16_t half = 0;
    Check(memory.Read16(0x80004004, half) && half == 0x0506,
          "reads guest halfwords in big-endian order");

    Check(memory.Write32(0x80005000, 0x12345678) &&
          memory.Read32(0x80005000, word) && word == 0x12345678,
          "writes and reads guest words");
    Check(memory.Write64(0x80005000, 0x1122334455667788ull),
          "writes guest doublewords");
    std::uint64_t doubleword = 0;
    Check(memory.Read64(0x80005000, doubleword) &&
          doubleword == 0x1122334455667788ull,
          "reads guest doublewords in big-endian order");

    std::uint8_t zero = 0xFF;
    Check(memory.Read8(0x80006000, zero) && zero == 0,
          "BSS is initially zero-filled");
    Check(!memory.Read32(0x80007000, word),
          "unmapped guest reads fail rather than aliasing host memory");
    Check(!memory.Write8(0x7FFFFFFF, 0),
          "unmapped guest writes fail");

    const std::size_t before = memory.regions().size();
    Check(!memory.MapRegion(0x80004004, 16,
                            double_rock::runtime::RegionKind::Data, error) &&
          memory.regions().size() == before,
          "overlapping map is rejected without modifying the address space");
    Check(!memory.Read64(0xFFFFFFFC, doubleword),
          "read crossing the 32-bit address limit fails safely");
    Check(!memory.Write32(0x8000500A, 0xAABBCCDD),
          "multi-byte write beyond a mapped region is rejected");

    double_rock::runtime::GuestMemory conflict;
    Check(conflict.MapRegion(0x80005000, 4,
                             double_rock::runtime::RegionKind::Data, error),
          "creates a pre-existing region for atomic-map test");
    const std::size_t conflict_count = conflict.regions().size();
    Check(!conflict.MapDol(dol_bytes.data(), dol_bytes.size(), image, error) &&
          conflict.regions().size() == conflict_count,
          "failed DOL mapping leaves the previous address space untouched");
    Check(conflict.regions().front().base == 0x80005000,
          "atomic-map failure preserves the original region");

    auto bss_data_overlap_dol = ValidDol();
    PutBE32(bss_data_overlap_dol, 0xD8, 0x80005004);
    PutBE32(bss_data_overlap_dol, 0xDC, 0x10);
    double_rock::dol::Image bss_data_overlap_image;
    Check(double_rock::dol::Parse(bss_data_overlap_dol.data(),
                                  bss_data_overlap_dol.size(),
                                  bss_data_overlap_image, error),
          "parses a DOL whose BSS range overlaps initialized data");
    double_rock::runtime::GuestMemory bss_data_overlap_memory;
    Check(bss_data_overlap_memory.MapDol(bss_data_overlap_dol.data(),
                                         bss_data_overlap_dol.size(),
                                         bss_data_overlap_image, error),
          "maps BSS gaps without replacing overlapping initialized data");
    std::uint8_t overlap_byte = 0;
    Check(bss_data_overlap_memory.Read8(0x80005004, overlap_byte) &&
          overlap_byte == 0xA4,
          "initialized data bytes take precedence inside the BSS range");
    Check(bss_data_overlap_memory.Read8(0x8000500C, overlap_byte) &&
          overlap_byte == 0,
          "uncovered BSS bytes are zero-filled after overlapping data");
    Check(!bss_data_overlap_memory.Read8(0x80005014, overlap_byte),
          "BSS mapping ends at the declared BSS boundary");

    // Full RAM windows back ordinary guest stack/heap addresses while
    // preserving DOL-loaded bytes and keeping MMIO outside the mapped ranges.
    double_rock::runtime::GuestMemory ram_windows;
    Check(ram_windows.MapDol(dol_bytes.data(), dol_bytes.size(), image, error),
          "maps DOL before adding full guest RAM windows");
    Check(ram_windows.MapAddressWindow(0x80000000u, 0x01800000u,
                                       double_rock::runtime::RegionKind::Ram, error),
          "maps the complete 24 MiB MEM1 window around existing DOL regions");
    Check(ram_windows.MapAddressWindow(0x90000000u, 0x04000000u,
                                       double_rock::runtime::RegionKind::Ram, error),
          "maps the complete 64 MiB MEM2 window sparsely");
    Check(ram_windows.IsMappedRange(0x80005000u, 4) &&
          ram_windows.IsMappedRange(0x80500268u, 4) &&
          ram_windows.IsMappedRange(0x817FFFE0u - 16u, 16) &&
          ram_windows.IsMappedRange(0x90000000u, 4) &&
          ram_windows.IsMappedRange(0x93FFFFFCu, 4),
          "MEM1 stack/heap and full MEM2 range have backing");
    std::size_t allocated_ram_pages = 0u;
    for (const auto& region : ram_windows.regions()) {
        if (region.kind == double_rock::runtime::RegionKind::Ram)
            allocated_ram_pages += region.bytes.allocated_pages();
    }
    Check(allocated_ram_pages == 0u,
          "mapping full MEM1 and MEM2 windows allocates no RAM data pages");
    Check(ram_windows.IsMappedRange(0xC0000000u, 4) &&
          !ram_windows.IsMappedRange(0xCC003000u, 4),
          "uncached MEM1 aliases cached RAM while unrelated MMIO remains unmapped");

    double_rock::runtime::GuestMemory bootstrap_mmio;
    Check(bootstrap_mmio.MapRegion(0xCC003000u, 0x100u,
                                   double_rock::runtime::RegionKind::Mmio, error) &&
          bootstrap_mmio.MapRegion(0xCD000000u, 0x400u,
                                   double_rock::runtime::RegionKind::Mmio, error),
          "maps only the explicitly requested bootstrap MMIO windows");
    std::uint32_t register_value = 0u;
    Check(bootstrap_mmio.Write32(0xCC003004u, 0x000000F0u) &&
          bootstrap_mmio.Read32(0xCC003004u, register_value) &&
          register_value == 0x000000F0u,
          "PI interrupt-mask register backing preserves a 32-bit write");
    Check(bootstrap_mmio.Write32(0xCD000034u, 0x40000000u) &&
          bootstrap_mmio.Read32(0xCD000034u, register_value) &&
          register_value == 0x40000000u,
          "Wii PPC interrupt-mask register backing preserves a 32-bit write");
    Check(!bootstrap_mmio.IsMappedRange(0xCC000000u, 4) &&
          bootstrap_mmio.IsMappedRange(0xCD800180u, 4) &&
          bootstrap_mmio.IsMappedRange(0xCD8001D0u, 4) &&
          !bootstrap_mmio.IsMappedRange(0xCD800400u, 4),
          "maps only the Broadway-visible 0x400-byte Hollywood AHB mirror");
    Check(bootstrap_mmio.Write32(0xCD800180u, 0x12345678u) &&
          bootstrap_mmio.Read32(0xCD000180u, register_value) &&
          register_value == 0x12345678u &&
          bootstrap_mmio.Write32(0xCD0001D0u, 0xA5A55A5Au) &&
          bootstrap_mmio.Read32(0xCD8001D0u, register_value) &&
          register_value == 0xA5A55A5Au,
          "Hollywood register aliases share one big-endian backing store");
    Check(ram_windows.Read32(0x80005000u, word) && word == 0xA0A1A2A3u,
          "RAM-window mapping preserves initialized DOL data");
    Check(ram_windows.Read32(0x80500268u, word) && word == 0u,
          "uninitialized MEM1 stack space starts zero-filled");
    Check(ram_windows.Write32(0x80500268u, 0x12345678u) &&
          ram_windows.Read32(0x80500268u, word) && word == 0x12345678u,
          "guest stack writes work in zero-filled MEM1 RAM");
    std::uint64_t boundary_doubleword = 0u;
    Check(!memory.Write64(0x800060FCu, 0x1122334455667788ull),
          "a DOL BSS boundary without adjacent RAM remains unmapped");
    Check(ram_windows.IsMappedRange(0x800060FCu, 8u) &&
          ram_windows.Write64(0x800060FCu, 0x1122334455667788ull) &&
          ram_windows.Read64(0x800060FCu, boundary_doubleword) &&
          boundary_doubleword == 0x1122334455667788ull,
          "guest doubleword stores can span the DOL BSS-to-RAM boundary");
    Check(ram_windows.Write32(0x800060FEu, 0xAABBCCDDu) &&
          ram_windows.Read32(0x800060FEu, word) && word == 0xAABBCCDDu,
          "guest word stores can span adjacent DOL and RAM regions");
    Check(ram_windows.Write16(0x800060FFu, 0x5A6Bu) &&
          ram_windows.Read16(0x800060FFu, half) && half == 0x5A6Bu,
          "guest halfword stores can span adjacent DOL and RAM regions");

    allocated_ram_pages = 0u;
    for (const auto& region : ram_windows.regions()) {
        if (region.kind == double_rock::runtime::RegionKind::Ram)
            allocated_ram_pages += region.bytes.allocated_pages();
    }
    Check(allocated_ram_pages == 2u,
          "cross-region and stack writes allocate only their touched RAM pages");
    Check(ram_windows.Read32(0x92000000u, word) && word == 0u,
          "untouched sparse MEM2 reads as zero");
    Check(ram_windows.Write32(0x93FFFFFCu, 0xA1B2C3D4u) &&
          ram_windows.Read32(0x93FFFFFCu, word) && word == 0xA1B2C3D4u,
          "the highest word of the full MEM2 window is readable and writable");

    allocated_ram_pages = 0u;
    for (const auto& region : ram_windows.regions()) {
        if (region.kind == double_rock::runtime::RegionKind::Ram)
            allocated_ram_pages += region.bytes.allocated_pages();
    }
    Check(allocated_ram_pages == 3u,
          "writing in MEM2 allocates only its touched 4 KiB page");

    double_rock::runtime::GuestMemory copied_ram = ram_windows;
    Check(copied_ram.Write32(0x93FFFFFCu, 0x55667788u) &&
          copied_ram.Read32(0x93FFFFFCu, word) && word == 0x55667788u &&
          ram_windows.Read32(0x93FFFFFCu, word) && word == 0xA1B2C3D4u,
          "copied guest RAM uses copy-on-write page isolation");
    Check(ram_windows.ZeroCacheBlock32(0x92000000u),
          "dcbz succeeds on a previously untouched sparse MEM2 page");
    allocated_ram_pages = 0u;
    for (const auto& region : ram_windows.regions()) {
        if (region.kind == double_rock::runtime::RegionKind::Ram)
            allocated_ram_pages += region.bytes.allocated_pages();
    }
    Check(allocated_ram_pages == 3u,
          "dcbz on an untouched sparse page does not allocate backing");


    auto unaligned_bss_dol = ValidDol();
    PutBE32(unaligned_bss_dol, 0xDC, 0x104u);
    double_rock::dol::Image unaligned_bss_image;
    double_rock::runtime::GuestMemory unaligned_bss_memory;
    Check(double_rock::dol::Parse(unaligned_bss_dol.data(),
                                  unaligned_bss_dol.size(),
                                  unaligned_bss_image, error) &&
          unaligned_bss_memory.MapDol(unaligned_bss_dol.data(),
                                      unaligned_bss_dol.size(),
                                      unaligned_bss_image, error) &&
          unaligned_bss_memory.MapAddressWindow(
              0x80000000u, 0x01800000u,
              double_rock::runtime::RegionKind::Ram, error),
          "maps a DOL with an unaligned BSS end and adjacent MEM1 RAM");
    Check(unaligned_bss_memory.Write32(0x80006100u, 0x12345678u) &&
          unaligned_bss_memory.ZeroCacheBlock32(0x80006100u) &&
          unaligned_bss_memory.Read32(0x80006100u, word) && word == 0u,
          "dcbz clears a 32-byte cache line spanning the DOL BSS-to-RAM boundary");
    std::size_t unaligned_bss_ram_pages = 0u;
    for (const auto& region : unaligned_bss_memory.regions()) {
        if (region.kind == double_rock::runtime::RegionKind::Ram)
            unaligned_bss_ram_pages += region.bytes.allocated_pages();
    }
    Check(unaligned_bss_ram_pages == 0u,
          "cross-region dcbz keeps untouched sparse RAM pages unallocated");

    double_rock::runtime::GuestBytes boundary_bytes;
    boundary_bytes.MakeSparse(2u * double_rock::runtime::GuestBytes::kPageSize);
    const std::uint8_t boundary_write[4] = {0x12u, 0x34u, 0x56u, 0x78u};
    std::uint8_t boundary_read[4] = {};
    Check(boundary_bytes.WriteBytes(
              double_rock::runtime::GuestBytes::kPageSize - 2u,
              boundary_write, sizeof(boundary_write)) &&
          boundary_bytes.ReadBytes(
              double_rock::runtime::GuestBytes::kPageSize - 2u,
              boundary_read, sizeof(boundary_read)) &&
          boundary_read[0] == 0x12u && boundary_read[1] == 0x34u &&
          boundary_read[2] == 0x56u && boundary_read[3] == 0x78u &&
          boundary_bytes.allocated_pages() == 2u,
          "sparse byte transfers work across a 4 KiB page boundary");
    Check(!boundary_bytes.WriteBytes(boundary_bytes.size() - 2u,
                                     boundary_write, sizeof(boundary_write)),
          "sparse byte writes reject ranges beyond the mapped region");

    double_rock::runtime::GuestMemory exi_trace_memory;
    Check(exi_trace_memory.MapRegion(0xCD006800u, 0x40u,
                                     double_rock::runtime::RegionKind::Mmio, error),
          "maps EXI bank for write-trace test");
    Check(exi_trace_memory.Write32(0xCD006800u, 0x00000120u) &&
          exi_trace_memory.Write32(0xCD00680Cu, 0x00000035u) &&
          exi_trace_memory.Write32(0xCD006810u, 0x12345678u),
          "records writes to EXI CSR, CR, and DATA registers");
    double_rock::runtime::ExiMmioWrite exi_writes[4]{};
    const std::size_t exi_write_count =
        exi_trace_memory.CopyRecentExiWrites(exi_writes, 4u);
    Check(exi_write_count == 3u &&
          exi_writes[0].address == 0xCD006800u && exi_writes[0].value == 0x120u &&
          exi_writes[1].address == 0xCD00680Cu && exi_writes[1].value == 0x35u &&
          exi_writes[2].address == 0xCD006810u && exi_writes[2].value == 0x12345678u,
          "EXI write trace preserves addresses, values, and chronological order");

    double_rock::runtime::GuestMemory exi_controller;
    Check(exi_controller.MapRegion(0xCD006800u, 0x40u,
                                   double_rock::runtime::RegionKind::Mmio, error),
          "maps EXI bank for controller-semantics test");
    Check(exi_controller.Write32(0xCD006800u, 0x00002000u) &&
          exi_controller.Write32(0xCD006800u, 0x00000200u) &&
          exi_controller.Read32(0xCD006800u, register_value) &&
          register_value == 0x00002200u,
          "EXI0 ROMDIS remains latched when software selects channel-0 CS2");
    Check(exi_controller.Write32(0xCD00680Cu, 0x00000015u) &&
          exi_controller.Read32(0xCD00680Cu, register_value) &&
          register_value == 0x00000014u &&
          exi_controller.Read32(0xCD006800u, register_value) &&
          register_value == 0x00002208u,
          "EXI immediate two-byte write clears TSTART and raises TCINT");
    Check(exi_controller.Write32(0xCD006800u, 0x00000208u) &&
          exi_controller.Read32(0xCD006800u, register_value) &&
          register_value == 0x00002200u,
          "EXI CSR TCINT status clears only when software writes one");

    double_rock::runtime::GuestMemory exi_unconnected_read;
    Check(exi_unconnected_read.MapRegion(0xCD006800u, 0x40u,
                                         double_rock::runtime::RegionKind::Mmio, error),
          "maps EXI bank for unconnected-device read test");
    Check(exi_unconnected_read.Write32(0xCD006800u, 0x00002000u) &&
          exi_unconnected_read.Write32(0xCD006800u, 0x00000200u) &&
          exi_unconnected_read.Write32(0xCD006810u, 0x12345678u) &&
          exi_unconnected_read.Write32(0xCD00680Cu, 0x00000031u),
          "issues observed four-byte immediate read on Wii channel-0 CS2");
    std::uint32_t exi0_cr = 0u;
    std::uint32_t exi0_data = 0u;
    Check(exi_unconnected_read.Read32(0xCD00680Cu, exi0_cr) &&
          exi0_cr == 0x00000030u &&
          exi_unconnected_read.Read32(0xCD006810u, exi0_data) &&
          exi0_data == 0xFFFFFFFFu &&
          exi_unconnected_read.Read32(0xCD006800u, register_value) &&
          register_value == 0x00002208u,
          "unconnected Wii CS2 read returns high bus data and completes with TCINT");

    double_rock::runtime::GuestMemory exi_internal_device_read;
    Check(exi_internal_device_read.MapRegion(0xCD006800u, 0x40u,
                                               double_rock::runtime::RegionKind::Mmio, error),
          "maps EXI bank for internal IPL-device protocol test");
    Check(exi_internal_device_read.Write32(0xCD006800u, 0x00000100u) &&
          exi_internal_device_read.Write32(0xCD006810u, 0x00000031u) &&
          exi_internal_device_read.Write32(0xCD00680Cu, 0x00000035u) &&
          exi_internal_device_read.Read32(0xCD00680Cu, exi0_cr) &&
          exi0_cr == 0x00000034u &&
          exi_internal_device_read.Write32(0xCD00680Cu, 0x00000031u) &&
          exi_internal_device_read.Read32(0xCD00680Cu, exi0_cr) &&
          exi0_cr == 0x00000030u &&
          exi_internal_device_read.Read32(0xCD006810u, exi0_data) &&
          exi0_data == 0x00000000u &&
          exi_internal_device_read.Read32(0xCD006800u, register_value) &&
          register_value == 0x00000108u,
          "CS1 command 0x00000031 completes and returns zero for unavailable IPL ROM data");

    double_rock::runtime::GuestMemory exi_sram_round_trip;
    Check(exi_sram_round_trip.MapRegion(0xCD006800u, 0x40u,
                                        double_rock::runtime::RegionKind::Mmio, error),
          "maps EXI bank for IPL SRAM round-trip test");
    Check(exi_sram_round_trip.Write32(0xCD006800u, 0x00000100u) &&
          exi_sram_round_trip.Write32(0xCD006810u, 0x20000100u) &&
          exi_sram_round_trip.Write32(0xCD00680Cu, 0x00000035u) &&
          exi_sram_round_trip.Write32(0xCD006810u, 0xDEADBEEFu) &&
          exi_sram_round_trip.Write32(0xCD00680Cu, 0x00000035u) &&
          exi_sram_round_trip.Write32(0xCD006800u, 0x00000008u) &&
          exi_sram_round_trip.Write32(0xCD006800u, 0x00000100u) &&
          exi_sram_round_trip.Write32(0xCD006810u, 0x20000100u) &&
          exi_sram_round_trip.Write32(0xCD00680Cu, 0x00000035u) &&
          exi_sram_round_trip.Write32(0xCD00680Cu, 0x00000031u) &&
          exi_sram_round_trip.Read32(0xCD006810u, exi0_data) &&
          exi0_data == 0xDEADBEEFu,
          "IPL SRAM command writes and reads back four bytes at the selected offset");

    double_rock::runtime::GuestMemory exi_sram_dma_read;
    Check(exi_sram_dma_read.MapRegion(0xCD006800u, 0x40u,
                                      double_rock::runtime::RegionKind::Mmio, error) &&
          exi_sram_dma_read.MapRegion(0x80001000u, 0x100u,
                                      double_rock::runtime::RegionKind::Ram, error),
          "maps EXI and guest RAM for IPL SRAM DMA regression test");
    Check(exi_sram_dma_read.Write32(0xCD006800u, 0x00000100u) &&
          exi_sram_dma_read.Write32(0xCD006810u, 0x20000100u) &&
          exi_sram_dma_read.Write32(0xCD00680Cu, 0x00000035u) &&
          exi_sram_dma_read.Write32(0xCD006804u, 0x00001000u) &&
          exi_sram_dma_read.Write32(0xCD006808u, 64u) &&
          exi_sram_dma_read.Write32(0xCD00680Cu, 0x00000003u),
          "executes 64-byte EXI0 CS1 SRAM DMA read into MEM1");
    std::uint8_t sram_byte0 = 0xFFu, sram_byte1 = 0xFFu;
    std::uint8_t sram_byte2 = 0xFFu, sram_byte3 = 0xFFu;
    std::uint8_t sram_language = 0xFFu, sram_sound = 0xFFu;
    Check(exi_sram_dma_read.Read8(0x80001000u, sram_byte0) &&
          exi_sram_dma_read.Read8(0x80001001u, sram_byte1) &&
          exi_sram_dma_read.Read8(0x80001002u, sram_byte2) &&
          exi_sram_dma_read.Read8(0x80001003u, sram_byte3) &&
          exi_sram_dma_read.Read8(0x80001012u, sram_language) &&
          exi_sram_dma_read.Read8(0x80001013u, sram_sound) &&
          sram_byte0 == 0x00u && sram_byte1 == 0x2Cu &&
          sram_byte2 == 0xFFu && sram_byte3 == 0xD0u &&
          sram_language == 0x00u && sram_sound == 0x2Cu,
          "DMA reads initialized IPL SRAM bytes and checksum into guest RAM");
    Check(exi_sram_dma_read.Read32(0xCD00680Cu, exi0_cr) &&
          (exi0_cr & 1u) == 0u &&
          exi_sram_dma_read.Read32(0xCD006800u, register_value) &&
          (register_value & 0x08u) != 0u,
          "EXI SRAM DMA clears TSTART and raises TCINT on completion");

    double_rock::runtime::GuestMemory exi_other_read_length;
    Check(exi_other_read_length.MapRegion(0xCD006800u, 0x40u,
                                           double_rock::runtime::RegionKind::Mmio, error),
          "maps EXI bank for unsupported-read-length isolation test");
    Check(exi_other_read_length.Write32(0xCD006800u, 0x00000200u) &&
          exi_other_read_length.Write32(0xCD006810u, 0x5A5A5A5Au) &&
          exi_other_read_length.Write32(0xCD00680Cu, 0x00000021u) &&
          exi_other_read_length.Read32(0xCD00680Cu, exi0_cr) &&
          exi0_cr == 0x00000021u &&
          exi_other_read_length.Read32(0xCD006810u, exi0_data) &&
          exi0_data == 0x5A5A5A5Au &&
          exi_other_read_length.Read32(0xCD006800u, register_value) &&
          register_value == 0x00000200u,
          "leaves other channel-0 CS2 read lengths unmodeled");

    // PATCH62: Wii Hollywood IOS IPC register/interrupt semantics.
    double_rock::runtime::GuestMemory wii_ipc;
    Check(wii_ipc.MapRegion(0xCD000000u, 0x400u,
                            double_rock::runtime::RegionKind::Mmio, error) &&
          wii_ipc.MapRegion(0xCC003000u, 0x100u,
                            double_rock::runtime::RegionKind::Mmio, error),
          "maps Hollywood IPC and PI register banks");
    constexpr std::uint32_t kIpcX1 = 1u << 0;
    constexpr std::uint32_t kIpcY2 = 1u << 1;
    constexpr std::uint32_t kIpcY1 = 1u << 2;
    constexpr std::uint32_t kIpcIY1 = 1u << 4;
    constexpr std::uint32_t kIpcIY2 = 1u << 5;
    constexpr std::uint32_t kIpcIrq30 = 1u << 30;
    constexpr std::uint32_t kPiWiiIpc = 0x00004000u;
    std::uint32_t ipc_request = 0u;
    Check(wii_ipc.Write32(0xCD000000u, 0x80001000u) &&
          wii_ipc.Write32(0xCD000004u, kIpcX1 | kIpcIY1 | kIpcIY2) &&
          wii_ipc.TakeWiiIpcRequest(ipc_request) && ipc_request == 0x80001000u,
          "PPC X1 publishes the PPCMSG request pointer for the IOS service");
    Check(!wii_ipc.TakeWiiIpcRequest(ipc_request),
          "a published IPC request can only be claimed once before acknowledgement");
    Check(wii_ipc.AcknowledgeWiiIpcRequest() &&
          wii_ipc.Read32(0xCD000004u, word) &&
          (word & kIpcX1) == 0u && (word & kIpcY2) != 0u,
          "IOS acknowledgement clears X1 and raises Y2");
    Check(wii_ipc.Read32(0xCD000030u, word) && (word & kIpcIrq30) != 0u,
          "enabled Y2 acknowledgement latches Hollywood PPC IRQ 30");
    Check(wii_ipc.Write32(0xCD000034u, kIpcIrq30) &&
          wii_ipc.Write32(0xCC003004u, kPiWiiIpc) &&
          wii_ipc.WiiIpcInterruptPending() &&
          wii_ipc.Read32(0xCC003000u, word) && (word & kPiWiiIpc) != 0u,
          "masked Hollywood IPC IRQ is reflected as the PI Wii IPC source");
    Check(wii_ipc.Write32(0xCD000004u, kIpcY2 | kIpcIY1 | kIpcIY2) &&
          wii_ipc.Write32(0xCD000030u, kIpcIrq30) &&
          !wii_ipc.WiiIpcInterruptPending(),
          "clearing Y2 then W1C-clearing PPC IRQFLAG deasserts IPC interrupt");
    Check(wii_ipc.PostWiiIpcReply(0x80001000u) &&
          wii_ipc.Read32(0xCD000008u, word) && word == 0x80001000u &&
          wii_ipc.Read32(0xCD000004u, word) && (word & kIpcY1) != 0u &&
          wii_ipc.Read32(0xCD000030u, word) && (word & kIpcIrq30) != 0u &&
          wii_ipc.WiiIpcInterruptPending(),
          "IOS reply publishes ARMMSG/Y1 and raises an enabled PPC IPC interrupt");
    Check(wii_ipc.Write32(0xCD000004u, kIpcY1 | kIpcIY1 | kIpcIY2) &&
          wii_ipc.Write32(0xCD000030u, kIpcIrq30) &&
          !wii_ipc.WiiIpcInterruptPending(),
          "guest reply acknowledgement and IRQ W1C clear the pending IPC line");

    double_rock::runtime::GuestMemory wii_ipc_ctrl_write;
    Check(wii_ipc_ctrl_write.MapRegion(0xCD000000u, 0x400u,
                                       double_rock::runtime::RegionKind::Mmio, error),
          "maps Hollywood IPC bank for PPCCTRL write-mask test");
    Check(wii_ipc_ctrl_write.Write32(0xCD000004u, kIpcY2 | kIpcIY2) &&
          wii_ipc_ctrl_write.Read32(0xCD000030u, word) &&
          (word & kIpcIrq30) != 0u,
          "PPCCTRL latches IRQ30 when the same write enables IY2 and acknowledges Y2");

    // PATCH41B: DSP RES reset-completion tests
    double_rock::runtime::GuestMemory dsp_reset_mmio;
    Check(dsp_reset_mmio.MapRegion(0xCC005000u, 0x200u,
                                   double_rock::runtime::RegionKind::Mmio, error),
          "maps the DSP register bank for reset-semantics tests");
    std::uint16_t dsp_control_status = 0xFFFFu;
    Check(dsp_reset_mmio.Write16(0xCC00500Au, 0x0004u) &&
          dsp_reset_mmio.Read16(0xCC00500Au, dsp_control_status) &&
          dsp_control_status == 0x0004u,
          "preserves the DSP halted state when RES is not requested");
    Check(dsp_reset_mmio.Write16(0xCC00500Au, 0x08ADu) &&
          dsp_reset_mmio.Read16(0xCC00500Au, dsp_control_status) &&
          dsp_control_status == 0x0804u,
          "completes DSP RES and clears W1C status bits while preserving control bits");
    Check(dsp_reset_mmio.Write16(0xCC00500Cu, 0x0001u) &&
          dsp_reset_mmio.Read16(0xCC00500Cu, dsp_control_status) &&
          dsp_control_status == 0x0001u,
          "does not apply DSP reset semantics to adjacent MMIO registers");

    // DR-P1: 32-bit DSP mailbox accesses must use the same HLE callbacks as
    // separate high/low halfword accesses.
    struct DspMailboxProbe {
        std::uint16_t input_high{};
        std::uint32_t input_mail{};
        std::uint32_t output_mail{0xDCD10000u};
        unsigned input_count{};
        bool output_pending{true};
    } dsp_mail_probe;
    double_rock::runtime::GuestMemory dsp_word_mailbox;
    Check(dsp_word_mailbox.MapRegion(0xCC005000u, 0x200u,
                                     double_rock::runtime::RegionKind::Mmio, error),
          "maps DSP register bank for 32-bit mailbox bridge tests");
    dsp_word_mailbox.SetWiiDspMailboxCallbacks(
        &dsp_mail_probe,
        [](void* opaque, std::uint32_t address, std::uint16_t half) noexcept {
            auto* probe = static_cast<DspMailboxProbe*>(opaque);
            if (address == 0xCC005000u) {
                probe->input_high = half;
            } else if (address == 0xCC005002u) {
                probe->input_mail =
                    (static_cast<std::uint32_t>(probe->input_high) << 16u) | half;
                ++probe->input_count;
            }
        },
        [](void* opaque, std::uint32_t address, std::uint16_t& half) noexcept {
            auto* probe = static_cast<DspMailboxProbe*>(opaque);
            if (!probe->output_pending)
                return false;
            if (address == 0xCC005004u) {
                half = static_cast<std::uint16_t>(probe->output_mail >> 16u) |
                       0x8000u;
                return true;
            }
            if (address == 0xCC005006u) {
                half = static_cast<std::uint16_t>(probe->output_mail);
                probe->output_pending = false;
                return true;
            }
            return false;
        });
    Check(dsp_word_mailbox.Write32(0xCC005000u, 0x80F3A001u) &&
          dsp_mail_probe.input_count == 1u &&
          dsp_mail_probe.input_mail == 0x80F3A001u,
          "32-bit DSP mailbox IN write forwards ordered high/low halves to HLE");
    std::uint32_t dsp_word_mail = 0u;
    Check(dsp_word_mailbox.Read32(0xCC005004u, dsp_word_mail) &&
          dsp_word_mail == 0xDCD10000u && !dsp_mail_probe.output_pending,
          "32-bit DSP mailbox OUT read returns HLE mail and consumes low half");

    // PATCH42: DSP boot-ROM mailbox tests
    double_rock::runtime::GuestMemory dsp_boot_mailbox;
    Check(dsp_boot_mailbox.MapRegion(0xCC005000u, 0x200u,
                                     double_rock::runtime::RegionKind::Mmio, error),
          "maps DSP register bank for boot-ROM mailbox test");
    std::uint16_t dsp_mail_half = 0u;
    Check(dsp_boot_mailbox.Write16(0xCC00500Au, 0x0004u) &&
          dsp_boot_mailbox.Read16(0xCC005004u, dsp_mail_half) && dsp_mail_half == 0u,
          "does not queue boot-ready mail without a DSP reset request");
    Check(dsp_boot_mailbox.Write16(0xCC00500Au, 0x08ADu) &&
          dsp_boot_mailbox.Read16(0xCC005004u, dsp_mail_half) && dsp_mail_half == 0x8071u,
          "DSP reset queues boot-ROM ready high word with mailbox full bit");
    Check(dsp_boot_mailbox.Read16(0xCC005006u, dsp_mail_half) && dsp_mail_half == 0xFEEDu,
          "DSP boot-ROM ready low word contains 0xFEED");
    Check(dsp_boot_mailbox.Read16(0xCC005004u, dsp_mail_half) && dsp_mail_half == 0x0071u,
          "reading the mailbox low word clears the high-word full flag");
    Check(dsp_boot_mailbox.Write16(0xCC00500Au, 0x08ADu) &&
          dsp_boot_mailbox.Read16(0xCC005004u, dsp_mail_half) && dsp_mail_half == 0x8071u,
          "a later DSP reset can queue another boot-ready message");

    // PATCH44: DSP unhalt boot-ready mailbox tests
    double_rock::runtime::GuestMemory dsp_unhalt_mailbox;
    Check(dsp_unhalt_mailbox.MapRegion(0xCC005000u, 0x200u,
                                       double_rock::runtime::RegionKind::Mmio, error),
          "maps the DSP bank for halt-release mailbox tests");
    Check(dsp_unhalt_mailbox.Write16(0xCC00500Au, 0x00ACu),
          "sets DSP HALT before the ROM restart transition");
    Check(dsp_unhalt_mailbox.Read16(0xCC005004u, dsp_mail_half) && dsp_mail_half == 0u,
          "does not queue a boot-ready message while DSP remains halted");
    Check(dsp_unhalt_mailbox.Write16(0xCC00500Au, 0x00A8u) &&
          dsp_unhalt_mailbox.Read16(0xCC005004u, dsp_mail_half) && dsp_mail_half == 0x8071u,
          "releasing DSP HALT queues a second boot-ROM ready high word");
    Check(dsp_unhalt_mailbox.Read16(0xCC005006u, dsp_mail_half) && dsp_mail_half == 0xFEEDu,
          "halt-release boot-ROM response contains the 0xFEED low word");
    Check(dsp_unhalt_mailbox.Read16(0xCC005004u, dsp_mail_half) && dsp_mail_half == 0x0071u,
          "consuming halt-release boot mail clears the mailbox-ready flag");
    Check(dsp_unhalt_mailbox.Write16(0xCC00500Au, 0x00A8u) &&
          dsp_unhalt_mailbox.Read16(0xCC005004u, dsp_mail_half) && dsp_mail_half == 0x0071u,
          "writing an already-running DSP control state does not queue duplicate boot mail");

    // DR-142: DSP control trace counts acknowledgements without logging them.
    double_rock::runtime::GuestMemory dsp_trace_mmio;
    Check(dsp_trace_mmio.MapRegion(0xCC005000u, 0x200u,
                                   double_rock::runtime::RegionKind::Mmio, error),
          "maps the DSP bank for control trace tests");
    const auto& dsp_trace = dsp_trace_mmio.wii_dsp_control_trace();
    bool dsp_trace_writes_ok = dsp_trace_mmio.Write16(0xCC00500Au, 0x0805u) &&
        dsp_trace_mmio.Write16(0xCC00500Au, 0x0914u) &&
        dsp_trace_mmio.Write16(0xCC00500Au, 0x0910u);
    for (unsigned i = 0u; i < 100u; ++i) {
        dsp_trace_mmio.SetWiiDspAidInterrupt();
        dsp_trace_writes_ok = dsp_trace_writes_ok &&
            dsp_trace_mmio.Write16(0xCC00500Au, 0x0918u);
    }
    dsp_trace_writes_ok = dsp_trace_writes_ok &&
        dsp_trace_mmio.Write16(0xCC00500Au, 0x0918u);
    Check(dsp_trace_writes_ok && dsp_trace.writes == 104u &&
          dsp_trace.resets == 1u && dsp_trace.unhalts == 1u &&
          dsp_trace.aid_acks == 100u && dsp_trace.last_value == 0x0918u,
          "counts DSP resets, unhalts and only genuinely pending AID acknowledgements");
    Check(dsp_trace.state_changes == 3u && dsp_trace.states[0] == 0x0805u &&
          dsp_trace.states[1] == 0x0914u && dsp_trace.states[2] == 0x0910u,
          "repeated 0x0918 acknowledgements are not DSP control state changes");
    dsp_trace_mmio.Clear();
    Check(dsp_trace.writes == 0u && dsp_trace.state_changes == 0u,
          "clearing guest memory clears the DSP control trace");

    // DR-101: MM9 boot programs ARAM DMA with 32-bit stores to register
    // pairs, then polls DSP_CONTROL_STATUS.ARINT (bit 5). Wii maps ARAM to MEM2.
    double_rock::runtime::GuestMemory wii_aram_dma;
    Check(wii_aram_dma.MapAddressWindow(0x80000000u, 0x01800000u,
                                        double_rock::runtime::RegionKind::Ram, error) &&
          wii_aram_dma.MapAddressWindow(0x90000000u, 0x04000000u,
                                        double_rock::runtime::RegionKind::Ram, error) &&
          wii_aram_dma.MapRegion(0xCC005000u, 0x200u,
                                 double_rock::runtime::RegionKind::Mmio, error),
          "maps MEM1, Wii MEM2 and DSP registers for ARAM DMA tests");
    Check(wii_aram_dma.Write16(0xCC00500Au, 0x0004u),
          "initializes DSP control state before ARAM DMA");
    bool aram_pattern_ok = true;
    for (std::uint32_t i = 0u; i < 32u; ++i) {
        aram_pattern_ok = aram_pattern_ok &&
            wii_aram_dma.Write8(0x81000000u + i,
                                static_cast<std::uint8_t>(0xA0u + i));
    }
    Check(aram_pattern_ok &&
          wii_aram_dma.Write32(0xCC005020u, 0x01000000u) &&
          wii_aram_dma.Write32(0xCC005024u, 0x00000000u) &&
          wii_aram_dma.Write32(0xCC005028u, 0x00000020u),
          "32-bit DSP register stores start MEM1-to-MEM2 ARAM DMA");
    bool aram_copy_ok = true;
    for (std::uint32_t i = 0u; i < 32u; ++i) {
        std::uint8_t copied = 0u;
        aram_copy_ok = aram_copy_ok &&
            wii_aram_dma.Read8(0x90000000u + i, copied) &&
            copied == static_cast<std::uint8_t>(0xA0u + i);
    }
    std::uint32_t aram_mm_after = 0u;
    std::uint32_t aram_ar_after = 0u;
    std::uint32_t aram_count_after = 0u;
    Check(aram_copy_ok &&
          wii_aram_dma.Read16(0xCC00500Au, dsp_control_status) &&
          (dsp_control_status & 0x0020u) != 0u &&
          wii_aram_dma.Read32(0xCC005020u, aram_mm_after) &&
          wii_aram_dma.Read32(0xCC005024u, aram_ar_after) &&
          wii_aram_dma.Read32(0xCC005028u, aram_count_after) &&
          aram_mm_after == 0x01000020u && aram_ar_after == 0x00000020u &&
          aram_count_after == 0u,
          "MEM1-to-MEM2 DMA copies 32 bytes, advances addresses, clears count and raises ARINT");
    Check(wii_aram_dma.Write16(0xCC00500Au, 0x0020u) &&
          wii_aram_dma.Read16(0xCC00500Au, dsp_control_status) &&
          (dsp_control_status & 0x0020u) == 0u,
          "DSP ARINT status is write-one-to-clear");
    Check(wii_aram_dma.Write32(0xCC005020u, 0x01000000u) &&
          wii_aram_dma.Write32(0xCC005024u, 0x00000000u),
          "reprograms ARAM DMA address registers for reverse transfer");
    bool aram_reverse_pattern_ok = true;
    for (std::uint32_t i = 0u; i < 32u; ++i) {
        aram_reverse_pattern_ok = aram_reverse_pattern_ok &&
            wii_aram_dma.Write8(0x90000000u + i,
                                static_cast<std::uint8_t>(0x50u + i));
    }
    Check(aram_reverse_pattern_ok &&
          wii_aram_dma.Write32(0xCC005028u, 0x80000020u),
          "direction bit starts MEM2-to-MEM1 ARAM DMA");
    bool aram_reverse_copy_ok = true;
    for (std::uint32_t i = 0u; i < 32u; ++i) {
        std::uint8_t copied = 0u;
        aram_reverse_copy_ok = aram_reverse_copy_ok &&
            wii_aram_dma.Read8(0x81000000u + i, copied) &&
            copied == static_cast<std::uint8_t>(0x50u + i);
    }
    Check(aram_reverse_copy_ok &&
          wii_aram_dma.Read16(0xCC00500Au, dsp_control_status) &&
          (dsp_control_status & 0x0020u) != 0u &&
          wii_aram_dma.Read32(0xCC005020u, aram_mm_after) &&
          wii_aram_dma.Read32(0xCC005024u, aram_ar_after) &&
          wii_aram_dma.Read32(0xCC005028u, aram_count_after) &&
          aram_mm_after == 0x01000020u && aram_ar_after == 0x00000020u &&
          aram_count_after == 0x80000000u,
          "MEM2-to-MEM1 DMA copies data, advances addresses, clears count and raises ARINT");

    // Wii low physical MEM1 addresses alias the cached 0x80000000 window.
    // Exception vectors at 0x500 and low-memory globals at 0xC0/0xD4 use this.
    double_rock::runtime::GuestMemory low_mem1_alias;
    Check(low_mem1_alias.MapAddressWindow(0x80000000u, 0x01800000u,
                                         double_rock::runtime::RegionKind::Ram, error),
          "maps MEM1 backing for low-physical-alias tests");
    Check(low_mem1_alias.Write32(0x800000C0u, 0x81234560u) &&
          low_mem1_alias.Read32(0x000000C0u, word) && word == 0x81234560u,
          "low physical low-memory reads alias cached MEM1");
    Check(low_mem1_alias.Write32(0x00000500u, 0x7C000026u) &&
          low_mem1_alias.Read32(0x80000500u, word) && word == 0x7C000026u,
          "exception-vector writes at 0x500 alias cached MEM1");
    Check(low_mem1_alias.IsMappedRange(0x00003000u, 0x40u) &&
          !low_mem1_alias.IsMappedRange(0x017FFFFFu, 2u),
          "low physical MEM1 range is bounded at the 24 MiB boundary");

    // PATCH47: Wii MEM1 uncached alias tests
    double_rock::runtime::GuestMemory mem1_alias;
    Check(mem1_alias.MapRegion(0x80003000u, 0x2000u,
                               double_rock::runtime::RegionKind::Ram, error),
          "maps cached MEM1 backing for uncached-alias tests");
    Check(mem1_alias.IsMappedRange(0xC0003140u, 4u),
          "uncached MEM1 alias range is reported as mapped");
    Check(mem1_alias.Write32(0xC0003140u, 0x12345678u) &&
          mem1_alias.Read32(0x80003140u, word) && word == 0x12345678u,
          "uncached MEM1 write is visible through the cached alias");
    Check(mem1_alias.Write16(0x80003144u, 0xABCDu) &&
          mem1_alias.Read16(0xC0003144u, half) && half == 0xABCDu,
          "cached MEM1 write is visible through the uncached alias");
    Check(!mem1_alias.IsMappedRange(0xC17FFFFFu, 2u),
          "uncached MEM1 range crossing the 24 MiB alias boundary is rejected");
    Check(mem1_alias.Write32(0x80003160u, 0xFFFFFFFFu) &&
          mem1_alias.ZeroCacheBlock32(0xC0003160u) &&
          mem1_alias.Read32(0x80003160u, word) && word == 0u,
          "cache-block zero through uncached alias updates cached MEM1 bytes");

    // PATCH08: synchronous Wii SI controller transfer path.
    double_rock::runtime::GuestMemory si_controller;
    Check(si_controller.MapRegion(0xCD006400u, 0x40u,
                                  double_rock::runtime::RegionKind::Mmio, error) &&
          si_controller.MapRegion(0xCD006480u, 0x80u,
                                  double_rock::runtime::RegionKind::Mmio, error),
          "maps SI register and transfer-buffer windows for controller protocol tests");
    double_rock::runtime::WiiPadState pad{};
    pad.connected = true;
    pad.buttons = 0x1202u; // Start, B, and D-pad right
    pad.stick_x = 200u;
    pad.stick_y = 64u;
    pad.cstick_x = 190u;
    pad.cstick_y = 70u;
    pad.trigger_left = 0xD0u;
    pad.trigger_right = 0x60u;
    si_controller.SetWiiPadState(0u, pad);
    Check(si_controller.Write8(0xCD006480u, 0x40u) &&
          si_controller.Write8(0xCD006481u, 0x03u) &&
          si_controller.Write8(0xCD006482u, 0x00u),
          "writes the three-byte mode-3 direct controller command");
    constexpr std::uint32_t si_direct_start = (3u << 16u) | (8u << 8u) | 1u;
    Check(si_controller.Write32(0xCD006434u, si_direct_start),
          "starts a direct SI transfer on channel zero");
    std::uint32_t si_csr = 0u;
    Check(si_controller.Read32(0xCD006434u, si_csr) &&
          (si_csr & 0x80000001u) == 0x80000000u &&
          (si_csr & 0x20000000u) == 0u,
          "SI transfer completes immediately with TCINT set and TSTART clear");
    std::array<std::uint8_t, 8> si_report{};
    bool si_report_ok = true;
    for (std::size_t i = 0; i < si_report.size(); ++i)
        si_report_ok = si_report_ok &&
            si_controller.Read8(0xCD006480u + static_cast<std::uint32_t>(i),
                                si_report[i]);
    Check(si_report_ok && si_report[0] == 0x12u && si_report[1] == 0x82u &&
          si_report[2] == 200u && si_report[3] == 64u &&
          si_report[4] == 190u && si_report[5] == 70u &&
          si_report[6] == 0xD0u && si_report[7] == 0x60u,
          "mode-3 SI response packs buttons, sticks, and analog triggers in bus order");
    Check(si_controller.wii_si_stats().direct_commands == 1u,
          "SI diagnostics count a completed direct controller command");

    // PATCH09: an SI completion is a PI source only when both the SI
    // completion mask and the PI SI mask are enabled. The PI cause bit is
    // derived from SICOMCSR and is cleared at the device by W1C TCINT.
    double_rock::runtime::GuestMemory si_irq;
    Check(si_irq.MapRegion(0xCC003000u, 8u,
                           double_rock::runtime::RegionKind::Mmio, error) &&
          si_irq.MapRegion(0xCD006400u, 0x40u,
                           double_rock::runtime::RegionKind::Mmio, error) &&
          si_irq.MapRegion(0xCD006480u, 0x80u,
                           double_rock::runtime::RegionKind::Mmio, error),
          "maps PI and SI registers for SI interrupt-line tests");
    double_rock::runtime::WiiPadState irq_pad{};
    irq_pad.connected = true;
    si_irq.SetWiiPadState(0u, irq_pad);
    Check(si_irq.Write8(0xCD006480u, 0x40u) &&
          si_irq.Write8(0xCD006481u, 0x03u) &&
          si_irq.Write8(0xCD006482u, 0x00u),
          "prepares an SI direct-poll command for interrupt testing");
    constexpr std::uint32_t kTestPiSiMask = 1u << 3;
    constexpr std::uint32_t kTestSiTcint = 1u << 31;
    constexpr std::uint32_t kTestSiTcintMask = 1u << 30;
    constexpr std::uint32_t kTestSiTransfer =
        kTestSiTcintMask | (3u << 16u) | (8u << 8u) | 1u;
    Check(si_irq.Write32(0xCC003004u, 0u) &&
          si_irq.Write32(0xCD006434u, kTestSiTransfer),
          "completes an SI transfer while the PI SI source is masked");
    std::uint32_t pi_cause = 0u;
    Check(si_irq.Read32(0xCC003000u, pi_cause) &&
          (pi_cause & kTestPiSiMask) != 0u &&
          !si_irq.WiiSiInterruptPending(),
          "PI cause reports masked SI source without delivering an interrupt");
    Check(si_irq.Write32(0xCC003004u, kTestPiSiMask) &&
          si_irq.WiiSiInterruptPending(),
          "unmasking PI SI delivers the pending SI completion interrupt");
    Check(si_irq.Write32(0xCD006434u, kTestSiTcint | kTestSiTcintMask) &&
          si_irq.Read32(0xCC003000u, pi_cause) &&
          (pi_cause & kTestPiSiMask) == 0u &&
          !si_irq.WiiSiInterruptPending(),
          "W1C of SI TCINT deasserts the derived PI SI interrupt source");

    Check(si_controller.Write8(0xCD006480u, 0x40u) &&
          si_controller.Write8(0xCD006481u, 0x00u) &&
          si_controller.Write8(0xCD006482u, 0x00u) &&
          si_controller.Write32(0xCD006434u,
              (3u << 16u) | (8u << 8u) | 1u),
          "executes the mode-0 SI controller report variant");
    std::uint8_t si_mode0_triggers = 0u;
    Check(si_controller.Read8(0xCD006486u, si_mode0_triggers) &&
          si_mode0_triggers == 0xD6u,
          "mode-0 SI response packs trigger high nibbles");

    Check(si_controller.Write8(0xCD006480u, 0x41u) &&
          si_controller.Write32(0xCD006434u,
              (1u << 16u) | (10u << 8u) | 1u),
          "executes the one-byte SI origin command");
    std::uint8_t si_origin_last = 0xFFu;
    Check(si_controller.Read8(0xCD006489u, si_origin_last) &&
          si_origin_last == 0u,
          "SI origin response provides the full ten-byte Mode-5 layout");

    Check(si_controller.Write8(0xCD006480u, 0x00u) &&
          si_controller.Write32(0xCD006434u, (1u << 16u) | (3u << 8u) | 1u),
          "executes the SI controller identification command");
    std::uint8_t si_device_id = 0u;
    Check(si_controller.Read8(0xCD006480u, si_device_id) && si_device_id == 0x09u,
          "SI status response identifies a standard GameCube controller");

    pad.connected = false;
    si_controller.SetWiiPadState(0u, pad);
    Check(si_controller.Write8(0xCD006480u, 0x40u) &&
          si_controller.Write8(0xCD006481u, 0x03u) &&
          si_controller.Write8(0xCD006482u, 0x00u) &&
          si_controller.Write32(0xCD006434u, si_direct_start) &&
          si_controller.Read32(0xCD006434u, si_csr) &&
          (si_csr & 0x20000000u) != 0u,
          "disconnected SI channel reports COMERR instead of fabricated controller data");

    // DR-UNIFIED-HW-01: VI retrace and DSP AID/DSP interrupt routing.
    double_rock::runtime::GuestMemory vi_irq;
    Check(vi_irq.MapRegion(0xCC002000u, 0x80u,
                           double_rock::runtime::RegionKind::Mmio, error) &&
          vi_irq.MapRegion(0xCC003000u, 0x100u,
                           double_rock::runtime::RegionKind::Mmio, error),
          "maps VI and PI banks for retrace interrupt tests");
    Check(vi_irq.Write16(0xCC002030u, 0x100Au) &&
          vi_irq.Write32(0xCC003004u, 0x00000100u),
          "programs VI_DI0 compare line 10 and unmasks PI VI");
    vi_irq.AdvanceWiiVideoTimebase(60000u); // interlaced: line 15
    std::uint16_t vi_count = 0u;
    std::uint16_t vi_di0 = 0u;
    Check(vi_irq.Read16(0xCC00202Cu, vi_count) && vi_count > 10u &&
          vi_irq.Read16(0xCC002030u, vi_di0) && (vi_di0 & 0x9000u) == 0x9000u,
          "VI timebase advances the scanline and latches an enabled DI compare");
    Check(vi_irq.WiiVideoInterruptPending() &&
          vi_irq.Read32(0xCC003000u, pi_cause) && (pi_cause & 0x00000100u) != 0u,
          "latched VI compare is reflected in PI cause and external IRQ state");
    Check(vi_irq.Write16(0xCC002030u, vi_di0) &&
          vi_irq.WiiVideoInterruptPending() &&
          vi_irq.Read16(0xCC002030u, vi_di0) && (vi_di0 & 0x9000u) == 0x9000u,
          "writing a latched VI_DI status bit as one leaves it pending");
    Check(vi_irq.Write16(0xCC002030u,
                         static_cast<std::uint16_t>(vi_di0 & ~0x8000u)) &&
          !vi_irq.WiiVideoInterruptPending() &&
          vi_irq.Read16(0xCC002030u, vi_di0) && (vi_di0 & 0x9000u) == 0x1000u,
          "retail VI handler clears status by writing zero and preserves compare/enable");

    {   // DR-143: many small VI steps must equal the exact scanline formula.
        double_rock::runtime::GuestMemory vi_steps;
        Check(vi_steps.MapRegion(0xCC002000u, 0x80u,
                                 double_rock::runtime::RegionKind::Mmio, error),
              "maps VI bank for step test");
        Check(vi_steps.Write16(0xCC002002u, 0x0005u), "selects progressive video");
        constexpr std::uint64_t kUnits = 60750000ull * 1001ull;
        std::uint64_t ticks = 0u;
        bool exact = true;
        for (std::uint32_t step = 1u; ticks < 5000000u;
             step = step * 7u % 6007u + 1u) {
            vi_steps.AdvanceWiiVideoTimebase(step);
            ticks += step;
            const std::uint64_t units = ticks * 60000u;
            exact = exact && vi_steps.wii_vi_frame_count() == units / kUnits &&
                    vi_steps.wii_vi_current_line() == units % kUnits * 525u / kUnits;
        }
        Check(exact, "VI fast path matches the exact line and frame at every step");
    }

    double_rock::runtime::GuestMemory dsp_irq;
    Check(dsp_irq.MapRegion(0xCC005000u, 0x200u,
                            double_rock::runtime::RegionKind::Mmio, error) &&
          dsp_irq.MapRegion(0xCC003000u, 0x100u,
                            double_rock::runtime::RegionKind::Mmio, error),
          "maps DSP and PI banks for DSP interrupt tests");
    dsp_irq.SetWiiDspAidInterrupt();
    Check(dsp_irq.Write16(0xCC00500Au, 0x0010u) &&
          dsp_irq.Write32(0xCC003004u, 0x00000040u) &&
          dsp_irq.WiiDspInterruptPending() &&
          dsp_irq.Read16(0xCC00500Au, dsp_control_status) &&
          (dsp_control_status & 0x0008u) != 0u &&
          dsp_irq.Read32(0xCC003000u, pi_cause) && (pi_cause & 0x40u) != 0u,
          "DSP AID status plus AID mask raises the PI DSP source");
    Check(dsp_irq.Write16(0xCC00500Au, 0x0018u) &&
          !dsp_irq.WiiDspInterruptPending() &&
          dsp_irq.Read16(0xCC00500Au, dsp_control_status) &&
          (dsp_control_status & 0x0008u) == 0u,
          "DSP AID status clears on W1C without losing the control register interface");
    dsp_irq.SetWiiDspMailInterrupt(true);
    Check(dsp_irq.Write16(0xCC00500Au, 0x0100u) &&
          dsp_irq.WiiDspInterruptPending(),
          "DSP mailbox completion raises the masked DSP interrupt source");
    Check(dsp_irq.Write16(0xCC00500Au, 0x0180u) &&
          !dsp_irq.WiiDspInterruptPending(),
          "DSP mailbox interrupt status clears on W1C");

    // Wii GP write-gather pipe: 8/16/32/64-bit stores are a byte stream,
    // not ordinary memory-backed MMIO. Preserve PPC big-endian bus order.
    double_rock::runtime::GuestMemory gp_fifo_memory;
    GpFifoCapture gp_capture{};
    Check(!gp_fifo_memory.Write32(0xCC008000u, 0x12345678u),
          "rejects GP FIFO writes until a GX sink is attached");
    gp_fifo_memory.SetWiiGpFifoWriteSink(&gp_capture, &CaptureGpFifo);
    Check(gp_fifo_memory.Write8(0xCC008000u, 0xAAu) &&
          gp_fifo_memory.Write16(0xCC008000u, 0xBBCCu) &&
          gp_fifo_memory.Write32(0xCC008000u, 0xDDEEFF00u) &&
          gp_fifo_memory.Write64(0xCC008000u, 0x1122334455667788ull),
          "routes GP FIFO byte, halfword, word and doubleword stores");
    constexpr std::uint8_t expected_fifo_bytes[15] = {
        0xAAu, 0xBBu, 0xCCu, 0xDDu, 0xEEu, 0xFFu, 0x00u,
        0x11u, 0x22u, 0x33u, 0x44u, 0x55u, 0x66u, 0x77u, 0x88u
    };
    bool fifo_bytes_match = gp_capture.count == sizeof(expected_fifo_bytes);
    for (std::size_t i = 0; fifo_bytes_match && i < gp_capture.count; ++i)
        fifo_bytes_match = gp_capture.bytes[i] == expected_fifo_bytes[i];
    Check(fifo_bytes_match,
          "forwards GP FIFO stores in exact big-endian write-gather order");
    // Version 3.0: gathered stores arrive in the same order, later.
    gp_capture = {};
    Check(!gp_fifo_memory.GatherGp(1u, 4u), "stores are not gathered unless asked for");
    gp_fifo_memory.SetGpGathering(true);
    (void)gp_fifo_memory.GatherGp(0xFFFFFFAAu, 1u);
    (void)gp_fifo_memory.GatherGp(0xFFFFBBCCu, 2u);
    (void)gp_fifo_memory.GatherGp(0xDDEEFF00u, 4u);
    const bool waited = gp_capture.count == 0u;
    (void)gp_fifo_memory.Write64(0xCC008000u, 0x1122334455667788ull);
    fifo_bytes_match = gp_capture.count == sizeof(expected_fifo_bytes);
    for (std::size_t i = 0; fifo_bytes_match && i < gp_capture.count; ++i)
        fifo_bytes_match = gp_capture.bytes[i] == expected_fifo_bytes[i];
    Check(waited && fifo_bytes_match, "gathered stores keep their order and their bytes");
    bool at_once = true;
    for (const std::uint32_t value : {0x45000002u, 0x65012345u, 0x52004803u}) {
        gp_capture = {};
        (void)gp_fifo_memory.GatherGp(0x61u, 1u);
        (void)gp_fifo_memory.GatherGp(value, 4u);
        at_once = at_once && gp_capture.count == 5u;
    }
    Check(at_once, "picture ends, palettes and copies are passed on at once");
    gp_fifo_memory.Clear();
    Check(!gp_fifo_memory.Write8(0xCC008000u, 0x00u),
          "clear detaches the GP FIFO sink safely");

    double_rock::runtime::GuestMemory pe_memory;
    std::string pe_error;
    std::uint16_t pe_value = 0xFFFFu;
    Check(pe_memory.MapRegion(0xCC001000u, 0x100u, double_rock::runtime::RegionKind::Mmio, pe_error) &&
          pe_memory.Write16(0xCC00100Au, 0x000Fu) &&
          pe_memory.Read16(0xCC00100Au, pe_value) && pe_value == 0x0003u,
          "PE_ISR writes enable bits but cannot set the token/finish status flags");
    Check(pe_memory.Write8(0xCC00100Bu, 0x0Fu) &&
          pe_memory.Read16(0xCC00100Au, pe_value) && pe_value == 0x000Fu,
          "PE_ISR status flags can be raised by the hardware model");
    Check(pe_memory.Write16(0xCC00100Au, 0x0004u) &&
          pe_memory.Read16(0xCC00100Au, pe_value) && pe_value == 0x0008u,
          "PE_ISR write-one-to-clear acknowledges only the token flag and clears enables");
    Check(pe_memory.Write16(0xCC00100Au, 0x000Au) &&
          pe_memory.Read16(0xCC00100Au, pe_value) && pe_value == 0x0002u,
          "PE_ISR write-one-to-clear acknowledges the finish flag independently");
    Check(pe_memory.Write16(0xCC001008u, 0x1234u) &&
          pe_memory.Read16(0xCC001008u, pe_value) && pe_value == 0x1234u,
          "other PE registers remain plain 16-bit backing");
    double_rock::runtime::GuestMemory pe_unmapped;
    Check(!pe_unmapped.Write16(0xCC00100Au, 0x000Fu),
          "PE_ISR write still faults when the PE bank is unmapped");

    std::printf("\n%d failure(s)\n", failures);
    {   // DR-151: interlaced video raises its two field interrupts 60 times a
        // second in all, progressive video its one.
        for (const bool progressive : {false, true}) {
            double_rock::runtime::GuestMemory vi;
            Check(vi.MapRegion(0xCC002000u, 0x80u,
                               double_rock::runtime::RegionKind::Mmio, error) &&
                  vi.MapRegion(0xCC003000u, 0x100u,
                               double_rock::runtime::RegionKind::Mmio, error) &&
                  vi.Write16(0xCC002002u, progressive ? 0x0005u : 0x0001u) &&
                  vi.Write16(0xCC002030u, 0x1107u) &&
                  vi.Write16(0xCC002034u, progressive ? 0x0001u : 0x1001u) &&
                  vi.Write32(0xCC003004u, 0x00000100u),
                  "programs field interrupts");
            unsigned interrupts = 0u;
            for (std::uint32_t ticks = 0u; ticks < 60750000u; ticks += 1000u) {
                vi.AdvanceWiiVideoTimebase(1000u);
                if (!vi.WiiVideoInterruptPending()) continue;
                ++interrupts;
                (void)vi.Write16(0xCC002030u, 0x1107u);
                (void)vi.Write16(0xCC002034u, progressive ? 0x0001u : 0x1001u);
            }
            Check(interrupts >= 59u && interrupts <= 60u,
                  "one second of video has 60 retrace interrupts");
        }
    }
    {   // DR-151: remembered RAM lines.
        using double_rock::runtime::RegionKind;
        double_rock::runtime::GuestMemory a;
        Check(a.MapRegion(0x80000000u, 0x2000u, RegionKind::Ram, error) &&
              a.MapRegion(0xCC008000u, 0x1000u, RegionKind::Mmio, error),
              "maps memory for the line test");
        a.RememberLoad(0x80000010u);
        Check(a.DirectLoad(0x80000010u, 4u) == nullptr,
              "memory nobody wrote is not remembered");
        Check(a.Write32(0x80000010u, 0x11223344u), "writes a word");
        a.RememberLoad(0x80000010u);
        a.RememberStore(0x80000010u);
        a.RememberLoad(0xCC008000u);
        const std::uint8_t* load = a.DirectLoad(0x80000010u, 4u);
        std::uint8_t* store = a.DirectStore(0x80000010u, 4u);
        Check(load != nullptr && load[0] == 0x11u && load[3] == 0x44u && store == load,
              "a remembered line leads to the same bytes");
        Check(a.DirectLoad(0x800003FEu, 4u) == nullptr &&
              a.DirectLoad(0x80000410u, 4u) == nullptr &&
              a.DirectLoad(0xCC008000u, 4u) == nullptr,
              "line ends, other lines and registers take the ordinary path");
        double_rock::runtime::GuestMemory b = a;
        Check(a.DirectStore(0x80000010u, 4u) == nullptr &&
              b.DirectLoad(0x80000010u, 4u) == nullptr,
              "copying the memory forgets the lines on both sides");
        a.RememberStore(0x80000010u);
        Check(a.DirectStore(0x80000010u, 4u) == nullptr,
              "a shared page is not written directly");
        std::uint32_t value = 0u;
        Check(a.Write32(0x80000010u, 5u) && b.Read32(0x80000010u, value) &&
              value == 0x11223344u, "the copy keeps its own bytes");
        a.RememberStore(0x80000010u);
        a.Clear();
        Check(a.DirectStore(0x80000010u, 4u) == nullptr, "Clear forgets the lines");
    }
    {
        // MM9's free RAM starts at 804F0274, right behind its BSS. Every whole
        // line after that must be reachable directly, and hold the same bytes.
        double_rock::runtime::GuestMemory m;
        std::string error;
        Check(m.MapRegion(0x804F0274u, 0x20000u,
                          double_rock::runtime::RegionKind::Ram, error),
              "maps RAM at an unaligned address");
        bool stored = true, direct = true, same = true;
        for (std::uint32_t at = 0x804F0400u; at < 0x80510000u; at += 0x400u) {
            stored = stored && m.Write32(at, at) && m.Write32(at + 0x3FCu, ~at);
            m.RememberLoad(at);
            m.RememberStore(at);
            const std::uint8_t* first = m.DirectLoad(at, 4u);
            const std::uint8_t* last = m.DirectStore(at + 0x3FCu, 4u);
            direct = direct && first != nullptr && last == first + 0x3FCu;
            same = same && first != nullptr && first[3] == (at & 0xFFu) &&
                   first[1] == ((at >> 16u) & 0xFFu) && last != nullptr &&
                   last[3] == (~at & 0xFFu);
        }
        Check(stored && direct && same,
              "every whole line of unaligned RAM is directly accessible");
        const std::uint8_t bytes[8] = {1, 2, 3, 4, 5, 6, 7, 8};
        std::uint32_t low = 0u, high = 0u;
        bool crossed = true;
        for (std::uint32_t i = 0u; i < 8u; ++i)
            crossed = crossed && m.Write8(0x804F0FFCu + i, bytes[i]);
        Check(crossed && m.Read32(0x804F0FFCu, low) && m.Read32(0x804F1000u, high) &&
              low == 0x01020304u && high == 0x05060708u &&
              m.Read32(0x804F0FFEu, low) && low == 0x03040506u,
              "accesses across a page edge of unaligned RAM keep their bytes");
        Check(m.Write8(0x80510273u, 9u) && !m.Write8(0x80510274u, 9u),
              "unaligned RAM ends where it was mapped to end");
    }

    {
        // Version 3.0: memory a queued picture still needs.
        using double_rock::runtime::GuestMemory;
        struct Waiter {
            std::uint32_t waits{}, finished{};
            static std::uint32_t Wait(void* c, std::uint32_t epoch) noexcept {
                auto* w = static_cast<Waiter*>(c);
                ++w->waits;
                return w->finished = epoch;
            }
        } waiter;
        const auto owner = std::make_unique<GuestMemory>();
        GuestMemory& m = *owner;
        std::string error;
        m.MapRegion(0x80010000u, 0x10000u, double_rock::runtime::RegionKind::Ram, error);
        for (std::uint32_t at = 0x80010000u; at < 0x80012000u; at += 4u) m.Write32(at, at);
        m.RememberStore(0x80010800u);
        Check(m.StartGxGuard(&waiter, &Waiter::Wait, 0u), "guard starts");
        m.GuardForGx(0x00010820u, 32u, 1u); // GX uses physical addresses
        Check(m.DirectStore(0x80010820u, 4u) == nullptr, "a guarded line is no longer direct");
        Check(m.Write32(0x80010800u, 1u) && m.gx_guard_kept() == 0u && waiter.waits == 0u,
              "a neighbour of a guarded block is free");
        Check(m.Write32(0x80010820u, 0x80010820u) && m.gx_guard_kept() == 0u,
              "storing the same value again is free");
        Check(m.Write32(0x80010824u, 7u) && m.Write32(0x80010828u, 8u) &&
              m.gx_guard_kept() == 1u && waiter.waits == 0u, "a small store keeps the block once");
        std::uint8_t bytes[64];
        std::uint32_t word = 0u;
        const auto At = [&bytes](std::size_t i) {
            return static_cast<std::uint32_t>(bytes[i] << 24u | bytes[i + 1u] << 16u |
                                              bytes[i + 2u] << 8u | bytes[i + 3u]);
        };
        m.ReadRamBytes(0x80010810u, bytes, 64u);
        m.PatchForGx(0x00010810u, bytes, 64u, 1u);
        Check(At(0x14u) == 0x80010824u && At(0x18u) == 0x80010828u && At(0x30u) == 0x80010840u,
              "the picture still sees the old block");
        Check(m.Read32(0x80010824u, word) && word == 7u, "the game sees the new one");
        // The next picture uses the new contents, and is overtaken as well.
        m.GuardForGx(0x00010820u, 32u, 2u);
        m.Write32(0x80010824u, 9u);
        m.ReadRamBytes(0x80010820u, bytes, 32u);
        m.PatchForGx(0x00010820u, bytes, 32u, 2u);
        const std::uint32_t second = At(4u);
        m.ReadRamBytes(0x80010820u, bytes, 32u);
        m.PatchForGx(0x00010820u, bytes, 32u, 1u);
        Check(second == 7u && At(4u) == 0x80010824u && waiter.waits == 0u,
              "each picture sees the contents it was issued with");
        std::vector<std::uint8_t> large(256u, 5u);
        m.GuardForGx(0x00011000u, 256u, 2u);
        std::uint8_t* direct = m.RamRange(0x80011000u, 256u);
        Check(direct != nullptr && waiter.waits == 1u && waiter.finished == 2u,
              "a large store waits for the picture");
        m.GxFinished(2u);
        m.RememberStore(0x80010820u);
        Check(m.DirectStore(0x80010820u, 4u) != nullptr, "a finished picture guards nothing");
        m.ReadRamBytes(0x80010820u, bytes, 32u);
        m.PatchForGx(0x00010820u, bytes, 32u, 3u);
        Check(At(4u) == 9u, "later pictures see current memory");
        m.GuardForGx(0x00010820u, 32u, 3u);
        const std::uint8_t copied[4] = {1u, 2u, 3u, 4u};
        Check(m.WriteBytesForGx(0x80010820u, copied, 4u) && waiter.waits == 1u &&
              !m.WriteBytesForGx(0xCC008000u, copied, 4u),
              "texture copies pass the guard but reach no registers");
        m.StopGxGuard();
        Check(m.Write32(0x80010820u, 3u) && waiter.waits == 1u, "guard stops");
    }
    {
        // Two threads: one stores, one draws, for many pictures.
        using double_rock::runtime::GuestMemory;
        struct Shared {
            std::atomic<std::uint32_t> done{0u};
            static std::uint32_t Wait(void* c, std::uint32_t epoch) noexcept {
                auto& done = static_cast<Shared*>(c)->done;
                while (static_cast<std::int32_t>(done.load() - epoch) < 0) std::this_thread::yield();
                return done.load();
            }
        } shared;
        const auto owner = std::make_unique<GuestMemory>();
        GuestMemory& m = *owner;
        std::string error;
        constexpr std::uint32_t kPictures = 20000u, kBlocks = 24u;
        m.MapRegion(0x80010000u, 0x10000u, double_rock::runtime::RegionKind::Ram, error);
        for (std::uint32_t i = 0u; i < kBlocks * 32u; ++i) m.Write8(0x80010000u + i, 0u);
        m.StartGxGuard(&shared, &Shared::Wait, 0u);
        std::atomic<std::uint32_t> issued{0u};
        bool right = true;
        std::thread drawer([&] {
            for (std::uint32_t picture = 1u; picture <= kPictures; ++picture) {
                while (static_cast<std::int32_t>(issued.load() - picture) < 0) std::this_thread::yield();
                std::uint8_t bytes[kBlocks * 32u];
                m.ReadRamBytes(0x80010000u, bytes, sizeof(bytes));
                m.PatchForGx(0x00010000u, bytes, sizeof(bytes), picture);
                for (std::uint32_t i = 0u; i < sizeof(bytes); i += 4u)
                    right = right && bytes[i] == static_cast<std::uint8_t>((picture - 1u) * 3u);
                shared.done.store(picture);
            }
        });
        for (std::uint32_t picture = 1u; picture <= kPictures; ++picture) {
            m.GuardForGx(0x00010000u, kBlocks * 32u, picture);
            issued.store(picture);
            while (static_cast<std::int32_t>(picture - shared.done.load()) > 2) std::this_thread::yield();
            m.GxFinished(shared.done.load());
            for (std::uint32_t i = 0u; i < kBlocks * 32u; i += 4u)
                m.Write32(0x80010000u + i, (picture * 3u & 0xFFu) << 24u);
        }
        drawer.join();
        Check(right, "20000 pictures each see their own memory while the game stores on");
        Check(m.gx_guard_kept() != 0u, "and stores overtook some of them");
        m.StopGxGuard();
    }

    {
        double_rock::runtime::GuestMemory m;
        std::string error;
        bool ok = m.MapRegion(0x80000000u, 0x3000u, double_rock::runtime::RegionKind::Ram, error) &&
                  m.MapRegion(0x80500000u, 0x1000u, double_rock::runtime::RegionKind::Ram, error) &&
                  m.Write32(0x80500104u, 1u);
        // Both addresses use the same region hint.
        std::uint32_t value = 0u;
        ok = ok && m.Write32(0x80000500u, 2u) && m.Read32(0x80500104u, value) && value == 1u;
        m.RememberLoad(0x80500104u);
        m.RememberStore(0x80500104u);
        Check(ok && m.DirectLoad(0x80500104u, 4u) != nullptr &&
              m.DirectStore(0x80500104u, 4u) != nullptr,
              "a line is remembered although its region hint is taken");
    }

    return failures == 0 ? 0 : 1;
}

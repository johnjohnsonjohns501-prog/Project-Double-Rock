#ifdef __3DS__
#include <3ds.h>
#endif
#include "double_rock/native_runtime.hpp"
#include "double_rock/gx_pass.hpp"

#include "double_rock/exception_runtime.hpp"
#include "double_rock/integer_runtime.hpp"
#include "double_rock/dol_image.hpp"
#include "double_rock/ppc_memory_bridge.hpp"
#include "double_rock/ios_devices.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <cstdio>
#include <iomanip>
#include <limits>
#include <memory>
#include <sstream>
#include <utility>

namespace double_rock {
namespace runtime {
namespace {

#ifndef __3DS__
std::uint64_t MonotonicNowNanoseconds() noexcept {
    const auto elapsed = std::chrono::steady_clock::now().time_since_epoch();
    const auto ns =
        std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count();
    return ns > 0 ? static_cast<std::uint64_t>(ns) : 0u;
}
#endif

// DR-143: host clock units converted to the 60.75 MHz guest timebase with a
// 32.32 reciprocal, because ARMv6K divides 64-bit values in software. The
// fraction carries over between calls; the rate error is below 1e-9.
#ifdef __3DS__
std::uint64_t HostClockNow() noexcept { return svcGetSystemTick(); }
constexpr std::uint64_t kHostClockHz = 268111856ull;
#else
std::uint64_t HostClockNow() noexcept { return MonotonicNowNanoseconds(); }
constexpr std::uint64_t kHostClockHz = 1000000000ull;
#endif
constexpr std::uint32_t kTimebasePerHostUnit = static_cast<std::uint32_t>(
    ((60750000ull << 32u) + kHostClockHz / 2u) / kHostClockHz);

void AdvanceHostTimebase(
    ppc::PPCState& state,
    std::uint64_t& host_anchor,
    std::uint32_t& fraction,
    std::uint64_t max_ticks) noexcept {

    const std::uint64_t now = HostClockNow();
    if (host_anchor == 0u) {
        host_anchor = now;
        return;
    }
    if (now <= host_anchor)
        return;
    const std::uint64_t elapsed = now - host_anchor;
    host_anchor = now;
    const std::uint64_t ticks =
        ScaleHostClock(elapsed, kTimebasePerHostUnit, fraction);
    state.timebase += ticks < max_ticks ? ticks : max_ticks;
}

// DR-152: every address the runtime knows in a game. Both games were built from
// the same engine and Wii library, so each MM10 address is the same routine or
// variable: matched by its instructions, or through its callers.
struct TitleAddresses {
    std::uint64_t fingerprint; // DOL FNV-1a
    std::uint64_t title_id; // WR9E, WRXE
    std::uint32_t small_data_area; // r13
    std::uint32_t small_data_area2; // r2
    std::uint32_t ai_clock_wait_poll;
    std::uint32_t os_idle_loop;
    std::uint32_t system_call_vector; // source of the copy at 0xC00
    std::uint32_t uncompress_lz;
    std::uint32_t huffman_loop;
    std::uint32_t huffman_done;
    std::uint32_t huffman_need_input;
    std::uint32_t kpad_read;
    std::uint32_t wpad_probe;
    std::uint32_t kpad_status_bytes; // MM10 has room for MotionPlus
    std::uint32_t draw_order_loop; // r31 line, r30 priority
    std::uint32_t draw_order_done;
    std::uint32_t layer_routine;
    std::uint32_t layer_loop; // layers 3..0 of one line
    std::uint32_t layer_draw;
    std::uint32_t layer_done;
    std::uint32_t sprite_loop; // sprite list of one line
    std::uint32_t sprite_draw;
    std::uint32_t sprite_done;
    std::uint32_t sprite_strip; // one line of a plain sprite
    std::uint32_t sheet, sheet_palettes; // (picture, tiles, map, width, height); 16 rows
    std::uint32_t tile_loop; // tiles of one sheet, a rectangle each
    std::uint32_t tile_palette_region; // the game's GXTlutRegionCallback
    std::uint32_t gx_data; // below r2: the graphics library's state
    std::uint32_t palette_loop; // rows of one palette bank
    std::uint32_t byte_fill_loop; // eight stb, bdnz
    std::uint32_t save_gpr14;
    std::uint32_t restore_gpr14;
    std::uint32_t layer_state; // +0x40: register block
    std::uint32_t layer_control; // one word per layer
    std::uint32_t layer_objects; // the layers' textures and line tables
    std::uint32_t sprite_state; // +0x808 end, +0x80C start
    std::uint32_t line_sprite_count; // +4 the most in a line, +8 the sprites' textures
    std::uint32_t sprite_routines; // below r13
    std::uint32_t dc_zero_range;
    std::uint32_t bta_init;
    std::uint32_t ave_i2c_write;
    std::uint32_t ai_src_init;
    std::uint32_t interrupt_table_pointer;
    std::uint32_t default_exception_handler;
    std::uint32_t dvd_new_context;
    std::uint32_t dvd_ioctl_callback;
    std::uint32_t dvd_context_pool;
    std::uint32_t dvd_request_index; // below r13, as the next four
    std::uint32_t dvd_context_index;
    std::uint32_t dvd_request_pool;
    std::uint32_t dvd_active;
    std::uint32_t di_fd;
    std::uint32_t home_button_bootstrap;
    std::uint32_t home_button_state;
    std::uint32_t list_walk_begin; // traced MM9 loops; none in MM10
    std::uint32_t list_walk_end;
    std::uint32_t dvd_trace_begin;
    std::uint32_t dvd_trace_end;
    std::uint32_t ioctl_trace;
    std::uint32_t cnt_file_table;
    std::uint32_t copy_forward_loop;
    std::uint32_t copy_backward_loop;
    std::uint32_t copy_lines_up, copy_bytes_up, copy_lines_down; // memmove of 32 bytes, 1, 32
    std::uint32_t lock_mutex;
    std::uint32_t unlock_mutex;
    std::uint32_t reschedule_hint; // below r13
    std::uint32_t dlc_init;
    std::uint32_t dlc_list;
    std::uint32_t dlc_check;
    std::uint32_t dlc_exit;
    std::uint32_t dlc_loader_begin;
    std::uint32_t dlc_loader_end;
    std::uint32_t kpad_read_words[4];
    std::uint32_t wpad_probe_words[4];
    std::uint32_t draw_order_words[4];
    std::uint32_t palette_words[4];
    std::uint32_t cache_loops[5]; // invalidate, flush, store, flush no-sync, icbi
};
constexpr TitleAddresses kMm9Addresses = {
    0x3041BB0FD5E7BC10ull, // fingerprint
    0x0001000157523945ull, // title_id
    0x804F4660u, // small_data_area
    0x804F74A0u, // small_data_area2
    0x800F0070u, // ai_clock_wait_poll
    0x800F803Cu, // os_idle_loop
    0x800F7880u, // system_call_vector
    0x80120A18u, // uncompress_lz
    0x8012098Cu, // huffman_loop
    0x80120998u, // huffman_done
    0x801209B8u, // huffman_need_input
    0x80153190u, // kpad_read
    0x8015852Cu, // wpad_probe
    0x84u, // kpad_status_bytes
    0x800E7340u, // draw_order_loop
    0x800E736Cu, // draw_order_done
    0x800E6CF8u, // layer_routine
    0x800E6D40u, // layer_loop
    0x800E6D5Cu, // layer_draw
    0x800E6DF0u, // layer_done
    0x800E7BA0u, // sprite_loop
    0x800E7B20u, // sprite_draw
    0x800E7BACu, // sprite_done
    0x800E7C10u, // sprite_strip
    0x800E6FC8u, 0x803BCA80u, // sheet
    0x800E70C0u, // tile_loop
    0x800E800Cu, // tile_palette_region
    31680u, // gx_data
    0x800E818Cu, // palette_loop
    0x8009BF44u, // byte_fill_loop
    0x80182674u, // save_gpr14
    0x801826C0u, // restore_gpr14
    0x80301280u, // layer_state
    0x80281E48u, // layer_control
    0x8039B190u, // layer_objects
    0x8037C428u, // sprite_state
    0x803B9308u, // line_sprite_count
    29280u, // sprite_routines
    0x800F0590u, // dc_zero_range
    0x80164CD8u, // bta_init
    0x80107B8Cu, // ave_i2c_write
    0x80109BFCu, // ai_src_init
    0x804EEA60u, // interrupt_table_pointer
    0x800EF40Cu, // default_exception_handler
    0x80104BF4u, // dvd_new_context
    0x80102914u, // dvd_ioctl_callback
    0x804433A0u, // dvd_context_pool
    23172u, // dvd_request_index
    23168u, // dvd_context_index
    23148u, // dvd_request_pool
    23176u, // dvd_active
    29040u, // di_fd
    0x8009B0C8u, // home_button_bootstrap
    0x80316D28u, // home_button_state
    0x800F658Cu, // list_walk_begin
    0x800F6610u, // list_walk_end
    0x80103CC0u, // dvd_trace_begin
    0x80103DE0u, // dvd_trace_end
    0x8011945Cu, // ioctl_trace
    0x80383E70u, // cnt_file_table
    0x800063D4u, // copy_forward_loop
    0x800064F8u, // copy_backward_loop
    0x800062DCu, 0x800063B8u, 0x8000642Cu, // copy_lines_up, bytes_up, lines_down
    0x800F615Cu, // lock_mutex
    0x800F6238u, // unlock_mutex
    23516u, // reschedule_hint
    0x80026DD8u, // dlc_init
    0x8002701Cu, // dlc_list
    0x80027090u, // dlc_check
    0x80026EDCu, // dlc_exit
    0x800AAD68u, // dlc_loader_begin
    0x800AAFB0u, // dlc_loader_end
    {0x9421FF40u, 0x7C0802A6u, 0x900100C4u, 0x396100C0u},
    {0x9421FFF0u, 0x7C0802A6u, 0x3CA0804Au, 0x90010014u},
    {0x7FE3FB78u, 0x7FC4F378u, 0x4BFFF9B1u, 0x7FE3FB78u},
    {0x7C1CF040u, 0x4180FEFCu, 0x3C80803Cu, 0x5460881Cu},
    {0x800F04F4u, 0x800F0520u, 0x800F0550u, 0x800F0580u, 0x800F05D8u}};
constexpr TitleAddresses kMm10Addresses = {
    0x14546A109E60631Eull, // fingerprint
    0x0001000157525845ull, // title_id
    0x80680C40u, // small_data_area
    0x806857A0u, // small_data_area2
    0x80138F90u, // ai_clock_wait_poll
    0x80141160u, // os_idle_loop
    0x80140970u, // system_call_vector
    0x801874D0u, // uncompress_lz
    0x8018743Cu, // huffman_loop
    0x80187448u, // huffman_done
    0x80187468u, // huffman_need_input
    0x801D1A40u, // kpad_read
    0x8018BC20u, // wpad_probe
    0xF0u, // kpad_status_bytes
    0x80021ED8u, // draw_order_loop
    0x80021F04u, // draw_order_done
    0x8002187Cu, // layer_routine
    0x800218C4u, // layer_loop
    0x800218E0u, // layer_draw
    0x80021978u, // layer_done
    0x80022730u, // sprite_loop
    0x800226B0u, // sprite_draw
    0x8002273Cu, // sprite_done
    0x800227A0u, // sprite_strip
    0x80021B50u, 0x8048D340u, // sheet
    0x80021C48u, // tile_loop
    0x80022B9Cu, // tile_palette_region
    30824u, // gx_data
    0x80022D1Cu, // palette_loop
    0x8001C14Cu, // byte_fill_loop
    0x8015FCF4u, // save_gpr14
    0x8015FD40u, // restore_gpr14
    0x8050D360u, // layer_state
    0x802E7C70u, // layer_control
    0x8046BA50u, // layer_objects
    0x80596520u, // sprite_state
    0x80489BC8u, // line_sprite_count
    32744u, // sprite_routines
    0x801394D0u, // dc_zero_range
    0x8019C6F0u, // bta_init
    0x80151470u, // ave_i2c_write
    0x80153520u, // ai_src_init
    0x8067CCD0u, // interrupt_table_pointer
    0x801381A0u, // default_exception_handler
    0x8014E4C0u, // dvd_new_context
    0x8014BF90u, // dvd_ioctl_callback
    0x805CE2A0u, // dvd_context_pool
    15844u, // dvd_request_index
    15840u, // dvd_context_index
    15820u, // dvd_request_pool
    15848u, // dvd_active
    21560u, // di_fd
    0x8001B24Cu, // home_button_bootstrap
    0x80450410u, // home_button_state
    0u, // list_walk_begin
    0u, // list_walk_end
    0u, // dvd_trace_begin
    0u, // dvd_trace_end
    0u, // ioctl_trace
    0x80457598u, // cnt_file_table
    0x800044CCu, // copy_forward_loop
    0x800045F0u, // copy_backward_loop
    0x800043D4u, 0x800044B0u, 0x80004524u, // copy_lines_up, bytes_up, lines_down
    0x8013F0B0u, // lock_mutex
    0x8013F190u, // unlock_mutex
    16196u, // reschedule_hint
    0x8012DA08u, // dlc_init
    0x8012DC50u, // dlc_list
    0x8012DCC4u, // dlc_check
    0x8012DB10u, // dlc_exit
    0x8001E528u, // dlc_loader_begin
    0x8001E8C4u, // dlc_loader_end
    {0x38C00000u, 0x38E00000u, 0x48000008u, 0x00000000u},
    {0x9421FFF0u, 0x7C0802A6u, 0x3CA0805Fu, 0x90010014u},
    {0x7FE3FB78u, 0x7FC4F378u, 0x4BFFF99Du, 0x7FE3FB78u},
    {0x7C1CF040u, 0x4180FEFCu, 0x3C808049u, 0x5460881Cu},
    {0x8013942Cu, 0x8013945Cu, 0x8013948Cu, 0x801394BCu, 0x8013951Cu}};

const TitleAddresses& AddressesOf(NativeTitleProfile profile) noexcept {
    return profile == NativeTitleProfile::Mm10Wrxe ? kMm10Addresses : kMm9Addresses;
}
// The game being run. An app holds one game's code, and so one session; Prepare
// selects the table.
const TitleAddresses* T = &kMm9Addresses;

constexpr std::uint32_t kMm9StackBase = 0x81700000u;
constexpr std::size_t kMm9StackSize = 0x00100000u;
constexpr std::uint32_t kMm9StackPointer = 0x817FFFE0u;
// PATCH50: the OSGetTick delay poll inside __AIClockInit (0x800F0010). The
// guest only requires that *at least* the requested time elapse, so an
// instruction-counted timebase makes it burn ~12 guest instructions per tick.
// Each visit to the poll PC credits ~10 us (608 ticks at 60.75 MHz) so the
// wait completes in a bounded number of blocks instead of millions.
constexpr std::uint32_t kMm9AiClockWaitSkipTicks = 608u;
// DR-143: most guest time one block may take. Audio and video interrupts follow
// the guest clock; when it ran at wall-clock speed on a slower host, their
// handlers used 99% of all blocks and the game never reached its first draw.
// Now the game slows down instead. In QEMU, 24 ticks finished 218 game frames
// in 227 video fields; 48 finished 174 in 456 and 96 finished 76 in 909.
// DR-144: once the game plays sound, mixing at 24 ticks took nearly all blocks:
// 3 draw-dones in 10.5M blocks, against 124 at 8 ticks and 123 at 2.
constexpr std::uint64_t kMm9MaxTicksPerBlock = 8u;
// DR-144: OSSelectThread's idle loop only waits for an interrupt to make a
// thread runnable, so time may pass faster there without starving anything.
// DR-151: about one scanline, so waiting costs few blocks and no video line is
// stepped over.
constexpr std::uint64_t kMm9MaxIdleTicksPerBlock = 3800u;
constexpr std::uint64_t kMaxUnusedHostTicks = 1012500u; // one video field

// DR-143: DCZeroRange(r3=address, r4=bytes). MM9 clears about 81 MB through
// it during startup, one 32-byte dcbz per translated block.
// DR-144: CXUncompressLZ. A 640x480 startup image takes the guest loop over a
// million translated blocks.
constexpr std::uint32_t kMm9UncompressLzWords[] = {
    0x80E30000u, 0x39030004u, 0x88030000u, 0x54E6421Eu};
// DR-144: the bit loop inside CXReadUncompHuffman, which unpacks the 1.8 MB
// system font at about three translated blocks per input bit. The hook sits on
// the loop head, so the streaming context and all exits stay the guest's own.
constexpr std::uint32_t kMm9HuffmanLoopWords[] = {
    0x801D0004u, 0x2C000000u, 0x4181FEE4u, 0x801D0008u};
// DR-144: MM9 reads only Wii Remotes, through KPADRead(channel, samples, count)
// and WPADProbe(channel, type). Bluetooth start-up is bypassed, so without
// these hooks both report that no controller exists.
// DR-150: MM9 draws scanline by scanline. For each of 224 lines and 4
// priorities it walks 4 background layers and the whole sprite list, and
// almost every step finds nothing to draw. Those walks, and the loop that
// converts palettes one colour at a time, were about 60% of all blocks. The
// hooks only skip steps that draw nothing; the guest still does all drawing.
// The compiler's _savegpr_14.._savegpr_31 and _restgpr_14.._restgpr_31: one
// stw/lwz rN,-4*(32-N)(r11) each, then blr. Every one was a block of its own.
constexpr std::uint32_t kMm9DrawLines = 0xE0u;
constexpr std::uint32_t kMm9MaxSprites = 4096u;
constexpr std::uint32_t kMm9DcZeroRangeWords[] = {
    0x28040000u, 0x4C810020u, 0x546506FEu, 0x7C842A14u, 0x3884001Fu,
    0x5484D97Eu, 0x7C8903A6u, 0x7C001FECu, 0x38630020u, 0x4200FFF8u,
    0x4E800020u};
// DR-143: "dcXX 0,r3 / addi r3,r3,32 / bdnz" loops. The runtime has no guest
// cache, so the cache instruction is already translated to nothing; only the
// register effects remain. They took two thirds of all blocks during audio.
constexpr std::uint32_t kCacheLoopWords[5] = { // in the order of cache_loops
    0x7C001BACu, 0x7C0018ACu, 0x7C00186Cu, 0x7C0018ACu, 0x7C001FACu};
// MM9 WR9E startup entry points verified against the supplied DOL.
// BTA_Init performs Wii Bluetooth HCI bring-up; no Wii Bluetooth controller
// exists on New 3DS. The AVE I2C writer only configures the Wii's analog video
// encoder over GPIOB pins 14/15; the 3DS presents through its own framebuffer.
// __AI_SRC_Init: calibrates the Wii audio DSP's sample-rate converter by timing
// AI_SCNT ticks to within a few microseconds.
constexpr std::uint32_t kMm9AveI2cAddress = 0xE0u;
constexpr std::uint32_t kMm9ExternalVector = 0x00000500u;
constexpr std::uint32_t kMm9VectorTemplateBytes = 0x98u;
constexpr std::uint32_t kMm9VectorNumberWordOffset = 0x68u;
constexpr std::uint32_t kMm9VectorNumber = 4u; // WR9E OSExceptionVector uses exception ID 4 for 0x500
constexpr std::uint32_t kMm9ExceptionTable = 0x00003000u;
// The retail WR9E OSInterruptInit stores its 32-entry handler-table base
// through this SDA global. Until the guest initializes it, an external IRQ
// can make __OSDispatchInterrupt index low memory instead of a real table.
constexpr std::uint32_t kMm9InterruptHandlerTableBytes = 32u * 4u;
constexpr std::uint32_t kMm9ExceptionContextPointer = 0x000000C0u;
constexpr std::uint32_t kMm9CurrentContextPointer = 0x000000D4u;
constexpr std::uint32_t kMm9ContextSaveBytes = 0x1A4u;
constexpr std::uint32_t kMm9HandlerContextBytes = 0x1C4u;
// MM9's 0x8009B0C8 bootstrap loads and initializes the Wii Home Button
// overlay from console-only HomeButton3/HomeButtonSe assets. New 3DS owns
// the HOME UI, so adapt that subsystem at its verified entry while preserving
// the retail routine's required GQR2-GQR5 setup and cleared HBM state bytes.
constexpr std::uint32_t kMm9DvdContextMagic = 0xFEEBDAEDu;
constexpr std::uint32_t kMm9DvdCallbackReturnSentinel = 0xFFFFFFFCu;
constexpr std::uint32_t kMsrVectorHandlerLookupBit = 0x00000002u;
constexpr std::uint32_t kMsrInstructionRelocation = 0x00000020u;
constexpr std::uint32_t kMsrDataRelocation = 0x00000010u;
constexpr std::uint32_t kMaxGxDisplayListDepth = 8u;
constexpr std::size_t kMaxGxDisplayListBytesPerWrite = 4u * 1024u * 1024u;
constexpr std::size_t kGxDisplayListReadChunkBytes = 512u;

// Retail WR9E's OSExceptionVector template, [__OSEVStart, __OSEVEnd).
// OSExceptionInit copies these 0x98 bytes to each low-memory vector and patches
// the `li r3, vector_number` word at offset 0x68. The final word is rfi.
constexpr std::uint32_t kMm9ExceptionVectorWords[] = {
    0x7C9043A6u, 0x808000C0u, 0x9064000Cu, 0x7C7042A6u,
    0x90640010u, 0x90A40014u, 0xA06401A2u, 0x60630002u,
    0xB06401A2u, 0x7C600026u, 0x90640080u, 0x7C6802A6u,
    0x90640084u, 0x7C6902A6u, 0x90640088u, 0x7C6102A6u,
    0x9064008Cu, 0x7C7A02A6u, 0x90640198u, 0x7C7B02A6u,
    0x9064019Cu, 0x7C651B78u, 0x60000000u, 0x7C6000A6u,
    0x60630030u, 0x7C7B03A6u, 0x38600000u, 0x808000D4u,
    0x54A507BDu, 0x40820014u, 0x3CA0800Fu, 0x38A5F40Cu,
    0x7CBA03A6u, 0x4C000064u, 0x546515BAu, 0x80A53000u,
    0x7CBA03A6u, 0x4C000064u
};
static_assert(sizeof(kMm9ExceptionVectorWords) == kMm9VectorTemplateBytes,
              "MM9 exception vector template size changed");

bool IsInstalledMm9ExternalVector(const GuestMemory& memory) noexcept {
    for (std::size_t i = 0; i < sizeof(kMm9ExceptionVectorWords) /
                                      sizeof(kMm9ExceptionVectorWords[0]); ++i) {
        std::uint32_t installed_word = 0u;
        const std::uint32_t offset = static_cast<std::uint32_t>(i * 4u);
        if (!memory.Read32(kMm9ExternalVector + offset, installed_word))
            return false;
        const bool patch_site = i == (kMm9VectorNumberWordOffset / 4u);
        const std::uint32_t expected_word = patch_site
            ? (kMm9ExceptionVectorWords[i] | kMm9VectorNumber)
            : i == 30u ? 0x3CA00000u | ((T->default_exception_handler + 0x8000u) >> 16u)
            : i == 31u ? 0x38A50000u | (T->default_exception_handler & 0xFFFFu)
            : kMm9ExceptionVectorWords[i];
        if (installed_word != expected_word)
            return false;
    }
    return true;
}

std::string Hex64(std::uint64_t value) {
    std::ostringstream out;
    out << "0x" << std::uppercase << std::hex << std::setw(16)
        << std::setfill('0') << value;
    return out.str();
}

bool IsCompiledEntry(const ppc::RecompileResult& result) {
    for (const ppc::RecompiledBlock& block : result.blocks) {
        if (block.guest_start == result.entry_point)
            return block.compiled;
    }
    return false;
}

// PATCH39B: validated Wii system-call vector dispatch
// __OSInitSystemCall copies this exact seven-instruction handler from
// 0x800F7880 to the MEM1 alias 0x80000C00. Verify both copies before using the
// already-compiled source block to service the low-vector exception.
bool IsInstalledMm9SystemCallVector(const GuestMemory& memory) noexcept {
    constexpr std::uint32_t kVectorCopy = 0x80000C00u;
    const std::uint32_t kVectorSource = T->system_call_vector;
    constexpr std::uint32_t kWords[] = {
        0x7D30FAA6u, // mfspr r9, HID0
        0x612A0008u, // ori r10, r9, 8
        0x7D50FBA6u, // mtspr HID0, r10
        0x4C00012Cu, // isync
        0x7C0004ACu, // sync
        0x7D30FBA6u, // mtspr HID0, r9
        0x4C000064u  // rfi
    };
    for (std::size_t i = 0; i < sizeof(kWords) / sizeof(kWords[0]); ++i) {
        std::uint32_t copied = 0u;
        std::uint32_t source = 0u;
        const std::uint32_t offset = static_cast<std::uint32_t>(i * 4u);
        if (!memory.Read32(kVectorCopy + offset, copied) ||
            !memory.Read32(kVectorSource + offset, source) ||
            copied != kWords[i] || source != kWords[i])
            return false;
    }
    return true;
}
} // namespace

// Where the sound library of a game does what DispatchVoiceOutParam and
// DispatchTrackSlots replace.
struct NativeRuntimeSession::SoundAddresses {
    std::uint32_t out_param;       // (voice, output 0-4, six floats)
    std::uint32_t out_param_words[4];
    std::uint32_t master;          // +0 output mode, +28..+40 volume fade
    std::uint32_t change_marks;    // in a voice; the low byte is what counts
    bool marks_are_16_bit;
    // Loops over the 16 track slots of a player: index and slot registers.
    struct SlotLoop {
        std::uint32_t entry, words[4], found, end;
        std::uint8_t index, slot, value;
    } loops[2];
    // The hand-over of the voices to the sound chip. It asks each of 31 lists
    // and sweeps all unused voices, 96 in total, 333 times a second.
    struct VoiceSweep {
        std::uint32_t lists, list_words[4], list_found, lists_end, heads;
        std::uint32_t sweep, sweep_words[4], sweep_found, sweep_end, blocks;
    } sweep;
    // Mega Man 9 only: hands eleven numbers of a sound to its voice, one call each.
    std::uint32_t push, push_words[4], push_end;
};
constexpr NativeRuntimeSession::SoundAddresses kMm9Sound = {
    0x801A30B0u, {0x9421FFE0u, 0x7C0802A6u, 0x2C040000u, 0x90010024u}, 0x804A1290u, 162u, false,
    {{0x80191A90u, {0x2C1F000Fu, 0x4081000Cu, 0x38600000u, 0x48000008u}, 0x80191AACu, 0x80191AC0u, 31u, 30u, 3u},
     {0x801917C8u, {0x2C19000Fu, 0x4081000Cu, 0x3B800000u, 0x48000008u}, 0x801917E4u, 0x801918C4u, 25u, 27u, 28u}},
    {0x8010C74Cu, {0x7F63DB78u, 0x4BFFD6CDu, 0x7C7A1B78u, 0x480001F4u}, 0x8010C754u, 0x8010C95Cu, 0x804436D0u,
     0x8010C9B0u, {0x2C190000u, 0x4082FFC0u, 0x800DA7CCu, 0x806DA7C0u}, 0x8010C980u, 0x8010C9B8u, 0x804EEE20u},
    0x8018AF90u, {0x3BA10038u, 0x3BE00000u, 0x807E00ECu, 0x7FE4FB78u}, 0x8018B008u};
constexpr NativeRuntimeSession::SoundAddresses kMm10Sound = {
    0x80253560u, {0x9421FFE0u, 0x7C0802A6u, 0x28040004u, 0x90010024u}, 0x80630630u, 162u, true, {},
    {0x8015620Cu, {0x7F63DB78u, 0x4BFFD551u, 0x7C7A1B78u, 0x480001F4u}, 0x80156214u, 0x8015641Cu, 0x805CE5F0u,
     0x80156470u, {0x2C190000u, 0x4082FFC0u, 0x800DC474u, 0x806DC468u}, 0x80156440u, 0x80156478u, 0x8067D0A8u},
    0u, {}, 0u};


NativeRuntimeSession::NativeRuntimeSession() noexcept = default;

NativeRuntimeSession::~NativeRuntimeSession() {
    Shutdown();
}

std::uint64_t NativeRuntimeSession::FingerprintFnv1a64(
    const std::uint8_t* bytes, std::size_t size) noexcept {
    if (bytes == nullptr && size != 0u)
        return 0u;
    std::uint64_t hash = 14695981039346656037ull;
    for (std::size_t i = 0; i < size; ++i) {
        hash ^= bytes[i];
        hash *= 1099511628211ull;
    }
    return hash;
}

std::size_t NativeRuntimeSession::RequiredExecutableBytes(
    const ppc::RecompileResult& compilation) noexcept {
    std::size_t required = 0u;
    for (const ppc::RecompiledBlock& block : compilation.blocks) {
        if (!block.compiled)
            continue;
        if (required > std::numeric_limits<std::size_t>::max() - 3u)
            return 0u;
        required = (required + 3u) & ~std::size_t{3u};
        if (block.arm_code.size() >
            std::numeric_limits<std::size_t>::max() - required)
            return 0u;
        required += block.arm_code.size();
    }
    return required;
}

bool NativeRuntimeSession::Prepare(const std::uint8_t* dol_bytes,
                                   std::size_t dol_size,
                                   const NativeRuntimeConfig& config,
                                   std::string& error) {
    Shutdown();
    error.clear();

    if (dol_bytes == nullptr || dol_size == 0u) {
        error = "native runtime DOL input is empty";
        return false;
    }
    const bool precompiled_mode =
        config.precompiled_executable_storage != nullptr ||
        config.precompiled_blocks != nullptr || config.precompiled_block_count != 0u ||
        config.precompiled_code_used_bytes != 0u || config.precompiled_dol_fingerprint != 0u;
    if (config.executable_capacity == 0u ||
        (precompiled_mode ? (config.precompiled_executable_storage == nullptr ||
                             config.executable_storage != nullptr ||
                             config.precompiled_blocks == nullptr ||
                             config.precompiled_block_count == 0u ||
                             config.precompiled_code_used_bytes == 0u ||
                             config.precompiled_dol_fingerprint == 0u)
                         : config.executable_storage == nullptr)) {
        error = precompiled_mode
            ? "precompiled executable image metadata is incomplete or conflicts with writable storage"
            : "native runtime requires a caller-provided executable arena";
        return false;
    }

    const std::uint64_t fingerprint = FingerprintFnv1a64(dol_bytes, dol_size);
    if (precompiled_mode && fingerprint != config.precompiled_dol_fingerprint) {
        error = "precompiled ARM code DOL fingerprint does not match the supplied game image";
        return false;
    }
    T = &AddressesOf(config.title_profile);
    if (config.title_profile != NativeTitleProfile::Generic &&
        fingerprint != T->fingerprint) {
        error = "MM9 WR9E CNT hooks refused: DOL fingerprint mismatch (got " +
                Hex64(fingerprint) + ")";
        return false;
    }
    if (config.enable_cnt_hooks &&
        config.title_profile == NativeTitleProfile::Generic) {
        error = "CNT hooks are only defined for the verified MM9 WR9E profile";
        return false;
    }
    title_profile_ = config.title_profile;
    ios::RegisterStmDevices(ios_server_);
    if (title_profile_ != NativeTitleProfile::Generic)
        save_status_ = ios::RegisterMm9SystemDevices(
            ios_server_, T->title_id, config.save_file == nullptr ? "" : config.save_file);
    idle_skip_ticks_total_ = 0u;
    mm9_home_button_bootstraps_bypassed_ = 0u;
    if (config.enable_cnt_hooks &&
        (config.content_store == nullptr || !config.content_store->mounted() ||
         config.content_store->title_id() != T->title_id)) {
        error = "MM9 CNT hooks require the base MM9 title content store (0001000157523945)";
        return false;
    }

    ppc::RecompileResult staged_compilation{};
    bool precompiled_entry = false;
    if (precompiled_mode) {
        if (!dol::Parse(dol_bytes, dol_size, staged_compilation.image, error)) {
            error = "cannot parse DOL for precompiled-code bootstrap: " + error;
            return false;
        }
        staged_compilation.entry_point = staged_compilation.image.entry_point;
        staged_compilation.blocks_discovered = config.precompiled_block_count;
        staged_compilation.blocks_compiled = config.precompiled_block_count;
        // Version 3.0: the descriptors are used where the linker put them. A
        // copy of them took 15.6 MB for MM10, which then ran out of memory.
        for (std::size_t i = 0; i < config.precompiled_block_count; ++i) {
            const ppc::PrecompiledBlockDescriptor& descriptor = config.precompiled_blocks[i];
            staged_compilation.instructions_discovered += descriptor.instruction_count;
            precompiled_entry = precompiled_entry ||
                descriptor.guest_start == staged_compilation.entry_point;
        }
    } else {
        if (!ppc::RecompileDol(dol_bytes, dol_size, config.recompile_options,
                               staged_compilation, error)) {
            error = "DOL recompilation failed: " + error;
            return false;
        }
        if (staged_compilation.blocks_failed != 0u ||
            staged_compilation.hit_instruction_limit ||
            staged_compilation.hit_function_limit ||
            staged_compilation.hit_indirect_target_limit ||
            staged_compilation.hit_function_pointer_seed_limit ||
            staged_compilation.unresolved_direct_calls != 0u ||
            !staged_compilation.unrecognized_addresses.empty()) {
            error = "native runtime refuses a partial recompile; inspect the recompilation report first";
            return false;
        }
    }
    if (precompiled_mode ? !precompiled_entry : !IsCompiledEntry(staged_compilation)) {
        error = "DOL entry point has no compiled translated block";
        return false;
    }

    const std::size_t required = precompiled_mode
        ? config.precompiled_code_used_bytes
        : RequiredExecutableBytes(staged_compilation);
    if (required == 0u) {
        error = "compiled DOL produced no executable bytes or the arena size overflowed";
        return false;
    }
    if (config.executable_capacity < required) {
        std::ostringstream out;
        out << "executable arena is too small: need " << required
            << " bytes, received " << config.executable_capacity;
        error = out.str();
        return false;
    }

    // DR-152: on the heap. A GuestMemory holds 40 KB of tables and the 3DS
    // main thread began with a 32 KB stack: as a local this overran it before
    // the first line of Prepare ran (data abort at SP+12).
    const auto staged_memory_owner = std::make_unique<GuestMemory>();
    GuestMemory& staged_memory = *staged_memory_owner;
    if (!staged_memory.MapDol(dol_bytes, dol_size,
                              staged_compilation.image, error)) {
        error = "guest DOL memory mapping failed: " + error;
        return false;
    }

    // Model the complete Wii RAM windows. DOL sections and BSS remain mapped
    // as their original regions; zero-filled gaps provide ordinary MEM1/MEM2
    // backing for startup stacks, heaps, and runtime data not present in the
    // DOL image.
    if (!staged_memory.MapAddressWindow(0x80000000u, 0x01800000u,
                                        RegionKind::Ram, error)) {
        error = "cannot map MEM1 guest RAM: " + error;
        return false;
    }
    if (!staged_memory.MapAddressWindow(0x90000000u, 0x04000000u,
                                        RegionKind::Ram, error)) {
        error = "cannot map MEM2 guest RAM: " + error;
        return false;
    }
    if (!staged_memory.FlattenMem1(error)) {
        error = "cannot place MEM1: " + error;
        return false;
    }

    // DR-107: the retail DVD context pool lives in the DOL BSS at
    // 0x804433A0. Its four 0x20-byte slots must carry the retail magic even
    // before the first async DVD callback is allocated. Seed only pristine
    // zeroed slots; preserve active owners and reject unexplained corruption.
    if (title_profile_ != NativeTitleProfile::Generic &&
        !SeedMm9DvdContextPool(staged_memory, error)) {
        error = "cannot initialize MM9 DVD context pool: " + error;
        return false;
    }

    // Wii low-memory bootstrap values consumed by Revolution OS timing code.
    // In particular, __AIClockInit at 0x800F0010 reads OS_BUS_CLOCK at
    // 0x800000F8 to convert OSGetTick deltas. Leaving this word zero makes
    // the conversion divisor zero and the guest spins forever in its wait.
    // Values are the retail Wii clocks (243 MHz bus, 729 MHz CPU), not the
    // GameCube values (162/486 MHz).
    constexpr std::uint32_t kWiiMem1Size = 0x01800000u;
    constexpr std::uint32_t kWiiBusClockHz = 0x0E7BE2C0u;
    constexpr std::uint32_t kWiiCpuClockHz = 0x2B73A840u;
    if (!staged_memory.Write32(0x80000028u, kWiiMem1Size) ||
        !staged_memory.Write32(0x800000F0u, kWiiMem1Size) ||
        !staged_memory.Write32(0x800000F8u, kWiiBusClockHz) ||
        !staged_memory.Write32(0x800000FCu, kWiiCpuClockHz)) {
        error = "cannot initialize Wii low-memory size/clock constants";
        return false;
    }

    // DR112_WII_GX_CP_BOOTSTRAP: the Wii GX Command Processor occupies
    // 0xCC000000..0xCC00007F and uses big-endian 16-bit register accesses.
    // At bootstrap the GP command/read engine is idle (CP_STATUS bits 3 and 2),
    // while WiiBrew documents CP_CONTROL defaults GPLE (bit 4), OFInt (bit 2) and
    // FIFOE (bit 0) as 1: 0x0015 in the libogc/Dolphin bit layout. The WiiBrew
    // page marks some defaults uncertain; retail GX init overwrites it with 0.
    // This backs the observed CP_CONTROL initialization write; it is not a
    // complete command-processor/FIFO engine or interrupt implementation.
    if (!staged_memory.MapRegion(0xCC000000u, 0x80u,
                                 RegionKind::Mmio, error)) {
        error = "cannot map Wii GX command processor register bank: " + error;
        return false;
    }
    if (!staged_memory.Write16(0xCC000000u, 0x000Cu) || // CP_STATUS: GP/read idle
        !staged_memory.Write16(0xCC000002u, 0x0015u)) { // CP_CONTROL: GPLE+OFInt+FIFOE
        error = "cannot initialize Wii GX command processor reset registers";
        return false;
    }

    // Wii GX Pixel Engine: 0xCC001000..0xCC0010FF, big-endian 16-bit registers.
    // __GXPEInit (0x801116A0) read-modify-writes PE_ISR at 0xCC00100A to
    // enable the token/finish interrupts and acknowledge their flags. Reset
    // state is all zero. This is register backing plus PE_ISR write-one-to-clear
    // semantics (in GuestMemory); PE token/finish interrupt generation is not
    // implemented here.
    if (!staged_memory.MapRegion(0xCC001000u, 0x100u,
                                 RegionKind::Mmio, error)) {
        error = "cannot map Wii GX pixel engine register bank: " + error;
        return false;
    }

    // Video Interface: 0x80 bytes of big-endian 16-bit registers. These reset
    // values match the in-tree GC3DS IPL model. This is register backing only;
    // beam timing, retrace events, and VI interrupts remain separate work.
    if (!staged_memory.MapRegion(0xCC002000u, 0x80u,
                                 RegionKind::Mmio, error)) {
        error = "cannot map Wii VI register bank: " + error;
        return false;
    }
    if (!staged_memory.Write16(0xCC002000u, 0x0F06u) || // VI_VTR
        !staged_memory.Write16(0xCC002048u, 0x2850u) || // VI_HSW
        !staged_memory.Write16(0xCC00206Eu, 0x0000u)) { // VI_VISEL
        error = "cannot initialize Wii VI reset registers";
        return false;
    }

    // PATCH53_WII_MEM2_BOOTSTRAP: reproduce the MEM2 fields supplied by IOS.
    // OSInit reads 0x80003124/0x80003128 and passes them to
    // OSSetMEM2ArenaLo/OSSetMEM2ArenaHi. Zero values leave the BSS defaults
    // (MEM2ArenaLo=0xFFFFFFFF, MEM2ArenaHi=0), which makes ClearMEM2Arena
    // call DCZeroRange with an invalid address. These are standard Wii
    // usable-MEM2 floor; the high boundary reserves 2 MiB for the DVD FST,
    // 128 KiB for IPC, and 128 KiB for IOS at MEM2's top.
    if (!staged_memory.Write32(0x80003118u, 0x04000000u) || // physical MEM2 size
        !staged_memory.Write32(0x8000311Cu, 0x04000000u) || // simulated MEM2 size
        !staged_memory.Write32(0x80003120u, 0x93FE0000u) || // PPC-addressable end
        !staged_memory.Write32(0x80003124u, 0x90000800u) || // usable MEM2 start
        !staged_memory.Write32(0x80003128u, 0x93DC0000u)) { // usable MEM2 end
        error = "cannot initialize Wii IOS MEM2 low-memory hand-off values";
        return false;
    }

    // PATCH55_WII_IOS_MEM2_LAYOUT / PATCH54_WII_IPC_ARENA_BOOTSTRAP:
    // derived from the existing IOS layout
    // formulas: 128 KiB IPC arena below a 128 KiB IOS-owned reservation,
    // with a 2 MiB DVD-FST reservation immediately below the IPC arena.
    if (!staged_memory.Write32(0x80003130u, 0x93FC0000u) || // IPC buffer lo
        !staged_memory.Write32(0x80003134u, 0x93FE0000u) || // IPC buffer hi
        !staged_memory.Write32(0x80003138u, 0x00000002u) || // Hollywood revision
        !staged_memory.Write32(0x80003148u, 0x93FE0000u) || // IOS reserved lo
        !staged_memory.Write32(0x8000314Cu, 0x94000000u)) { // physical MEM2 end
        error = "cannot initialize Wii IOS IPC arena low-memory values";
        return false;
    }

    // Bootstrap MMIO register backing for the first Wii OS hardware accesses
    // observed in MM9. The PI block owns 0xCC003000..0xCC0030FF, including
    // INTMR at 0xCC003004. The Wii Hollywood ACR block at 0xCD000000..0xCD0003FF
    // includes PPC_IRQMASK at 0xCD000034. These are register backing windows,
    // not a complete emulation of interrupt routing or IOS behavior.
    if (!staged_memory.MapRegion(0xCC003000u, 0x100u,
                                 RegionKind::Mmio, error)) {
        error = "cannot map PI bootstrap registers: " + error;
        return false;
    }
    // The MI register block is a separate 0x80-byte window. MM9's next
    // observed bootstrap access writes a 16-bit zero to MI_INT_MASK at
    // 0xCC00401C; leave the neighboring DSP/DI/SI blocks unmapped.
    if (!staged_memory.MapRegion(0xCC004000u, 0x80u,
                                 RegionKind::Mmio, error)) {
        error = "cannot map MI bootstrap registers: " + error;
        return false;
    }
    // PATCH40: Wii DSP register-bank bootstrap
    // The DSP interface occupies 0xCC005000..0xCC0051FF (0x200 bytes).
    // MM9 has now reached AR_SIZE at 0xCC005012. Map the documented register
    // bank instead of only DSP_CONTROL_STATUS so the guest's ARAM setup writes
    // are backed by MMIO memory. This is bootstrap register backing, not a
    // complete DSP, ARAM DMA, or audio implementation.
    if (!staged_memory.MapRegion(0xCC005000u, 0x200u,
                                 RegionKind::Mmio, error)) {
        error = "cannot map Wii DSP bootstrap register bank: " + error;
        return false;
    }
    // Dolphin's DSP reset state starts halted (DSPHalt = 1, mask 0x0004).
    // Its ARAM controller reset state is initialized: AR_MODE = 1 and
    // AR_REFRESH = 156. On Wii, ARAM is not physically present, so this
    // exposes the completed controller-init state without claiming DMA data
    // transfers are implemented.
    if (!staged_memory.Write16(0xCC00500Au, 0x0004u) ||
        !staged_memory.Write16(0xCC005016u, 0x0001u) ||
        !staged_memory.Write16(0xCC00501Au, 0x009Cu)) {
        error = "cannot initialize Wii DSP/ARAM bootstrap reset state";
        return false;
    }
    if (!staged_memory.MapRegion(0xCD000000u, 0x400u,
                                 RegionKind::Mmio, error)) {
        error = "cannot map Wii Hollywood bootstrap registers: " + error;
        return false;
    }
    // Serial Interface register file plus its 128-byte channel I/O buffer.
    // This backs the SDK's observed early SI setup/transfer accesses; it does
    // not yet emulate controller polling or peripheral responses.
    if (!staged_memory.MapRegion(0xCD006400u, 0x40u,
                                 RegionKind::Mmio, error)) {
        error = "cannot map Wii SI register bank: " + error;
        return false;
    }
    if (!staged_memory.MapRegion(0xCD006480u, 0x80u,
                                 RegionKind::Mmio, error)) {
        error = "cannot map Wii SI I/O buffer: " + error;
        return false;
    }

    // Wii DVD Interface register bank. DICVR is at +0x04, while +0x18 is
    // DILENGTH (DMA transfer length); both are inside the 0x40-byte bank.
    // MM9 reads DI_CONFIG at +0x24. Keep the whole register window backed so
    // direct PPC MMIO accesses and /dev/di IOCTLs share the same register state.
    if (!staged_memory.MapRegion(0xCD006000u, 0x40u,
                                 RegionKind::Mmio, error)) {
        error = "cannot map Wii DI register bank: " + error;
        return false;
    }
    if (!staged_memory.Write32(0xCD006024u, 0x00000001u)) {
        error = "cannot initialize Wii DI reset registers";
        return false;
    }

    // Wii Audio Interface: AI_CR, AI_VR, AI_SCNT and AI_IT. AIInit writes all
    // of them and calibrates against AI_SCNT, which GuestMemory advances from
    // the time base while AI_CR.PSTAT is set. All reset to zero.
    if (!staged_memory.MapRegion(0xCD006C00u, 0x10u,
                                 RegionKind::Mmio, error)) {
        error = "cannot map Wii AI register bank: " + error;
        return false;
    }
    // Wii EXI register bank: three channels, each with CSR, MAR, LENGTH,
    // CR and DATA registers at four-byte offsets. Map the documented 0x40-byte
    // bank as register backing so startup accesses do not require a sequence
    // of one-register patches. The memory-backed bank preserves guest writes
    // (notably immediate DATA writes) and returns initialized values on reads.
    // This is not yet a full EXI controller: CSR write-one-to-clear behavior,
    // transfer completion/interrupts, DMA, and attached-device protocols still
    // require a device-aware EXI implementation.
    if (!staged_memory.MapRegion(0xCD006800u, 0x40u,
                                 RegionKind::Mmio, error)) {
        error = "cannot map Wii EXI register bank: " + error;
        return false;
    }
    // Start all three channels with no external device selected, no pending
    // status/interrupt bits, and no transfer in progress.
    if (!staged_memory.Write32(0xCD006800u, 0u) ||  // EXI0CSR
        !staged_memory.Write32(0xCD00680Cu, 0u) ||  // EXI0CR
        !staged_memory.Write32(0xCD006814u, 0u) ||  // EXI1CSR
        !staged_memory.Write32(0xCD006820u, 0u) ||  // EXI1CR
        !staged_memory.Write32(0xCD006828u, 0u) ||  // EXI2CSR
        !staged_memory.Write32(0xCD006834u, 0u)) { // EXI2CR
        error = "cannot initialize Wii EXI register-bank reset state";
        return false;
    }

    std::uint32_t stack_base = config.stack_base;
    std::size_t stack_size = config.stack_size;
    std::uint32_t initial_stack_pointer = config.initial_stack_pointer;
    std::uint32_t small_data_area = config.small_data_area_base;
    std::uint32_t small_data_area2 = config.small_data_area2_base;
    if (config.title_profile != NativeTitleProfile::Generic) {
        // Values from ports/mm9/mm9.yml plus a reserved 1 MiB stack at the top
        // of its declared 24 MiB guest RAM window. Callers may override the
        // stack independently while retaining the title's SDA defaults.
        if (stack_base == 0u && stack_size == 0u && initial_stack_pointer == 0u) {
            stack_base = kMm9StackBase;
            stack_size = kMm9StackSize;
            initial_stack_pointer = kMm9StackPointer;
        }
        if (small_data_area == 0u) small_data_area = T->small_data_area;
        if (small_data_area2 == 0u) small_data_area2 = T->small_data_area2;
    }
    if ((stack_base == 0u) != (stack_size == 0u) ||
        (stack_size == 0u && initial_stack_pointer != 0u)) {
        error = "stack base, size, and initial pointer must be configured consistently";
        return false;
    }
    if (stack_size != 0u) {
        const std::uint64_t stack_end =
            static_cast<std::uint64_t>(stack_base) + stack_size;
        if (stack_end > 0x100000000ull ||
            initial_stack_pointer <= stack_base ||
            static_cast<std::uint64_t>(initial_stack_pointer) > stack_end ||
            (initial_stack_pointer & 0x0Fu) != 0u) {
            error = "initial guest stack pointer must be 16-byte aligned inside the configured stack region";
            return false;
        }
        // A stack inside MEM1/MEM2 is already backed by the RAM window.
        // Preserve a separate stack region only for custom stacks outside RAM.
        if (!staged_memory.IsMappedRange(stack_base, stack_size) &&
            !staged_memory.MapRegion(stack_base, stack_size,
                                     RegionKind::Stack, error)) {
            error = "cannot map guest stack: " + error;
            return false;
        }
    }

    std::unique_ptr<ppc::TranslatedBlockTable> staged_table;
    try {
        if (precompiled_mode) {
            staged_table.reset(new ppc::TranslatedBlockTable(
                config.precompiled_executable_storage, config.executable_base,
                config.executable_capacity, ppc::PrecompiledStorageTag{}));
        } else {
            staged_table.reset(new ppc::TranslatedBlockTable(
                config.executable_storage, config.executable_base,
                config.executable_capacity));
        }
    } catch (...) {
        error = "cannot allocate translated-block table metadata";
        return false;
    }
    if (precompiled_mode) {
        staged_table->Reserve(config.precompiled_block_count);
        for (std::size_t i = 0; i < config.precompiled_block_count; ++i) {
            const ppc::PrecompiledBlockDescriptor& descriptor = config.precompiled_blocks[i];
            if (!staged_table->AddPrecompiledBlock(descriptor, error)) {
                error = "cannot register precompiled block at " + Hex64(descriptor.guest_start) +
                        ": " + error;
                return false;
            }
        }
        if (staged_table->UsedBytes() != config.precompiled_code_used_bytes) {
            error = "precompiled block metadata does not cover the declared code size";
            return false;
        }
    } else {
        for (const ppc::RecompiledBlock& block : staged_compilation.blocks) {
            if (!block.compiled)
                continue;
            if (!staged_table->AddCompiledBlock(block.guest_start, block.guest_end,
                                                block.arm_code, error)) {
                error = "cannot add translated block at " + Hex64(block.guest_start) +
                        ": " + error;
                return false;
            }
        }
    }
    if (!staged_table->Finalize(config.instruction_cache_sync,
                                config.instruction_cache_context, error)) {
        error = "translated code finalization failed: " + error;
        return false;
    }

    // Commit the image, translated code, and architectural entry state only
    // after all validation and compilation steps have succeeded.
    memory_ = std::move(staged_memory);
    gx_fifo_.Reset();
    gx_bp_state_.Reset();
    gx_vertex_decoder_.Reset();
    gx_xf_loads_seen_ = 0u;
    audio_dma_.Reset();
    dsp_ax_hle_.Reset();
    dsp_ax_hle_.SetAllowUnknownBootMicrocode(
        title_profile_ != NativeTitleProfile::Generic);
    gx_display_list_stats_ = {};
    gx_display_list_depth_ = 0u;
    gx_display_list_bytes_this_write_ = 0u;
    interrupt_stats_ = {};
    in_interrupt_handler_ = false;
    mm9_startup_list_trace_ = {};
    mm9_startup_list_trace_next_ = 0u;
    mm9_startup_list_trace_count_ = 0u;
    gx_fifo_.SetDrawDataCallback(this, &NativeRuntimeSession::OnGxDrawData);
    gx_fifo_.SetDisplayListCallback(this, &NativeRuntimeSession::OnGxDisplayList);
    gx_fifo_.SetMemoryReader(this, &NativeRuntimeSession::ReadGuestMemory);
    (void)gx_fifo_.SetPaletteReader(this, &NativeRuntimeSession::TakeGxPalette);
    memory_.SetWiiGpFifoWriteSink(this, &NativeRuntimeSession::OnWiiGpFifoWrite);
    memory_.SetGpGathering(true);
    EnablePpcStoreTraces(false);
    memory_.SetWiiDspAudioDmaCallbacks(this,
        &NativeRuntimeSession::OnWiiDspAudioDmaWrite,
        &NativeRuntimeSession::OnWiiDspAudioDmaRead);
    memory_.SetWiiDspMailboxCallbacks(this,
        &NativeRuntimeSession::OnWiiDspMailboxWrite,
        &NativeRuntimeSession::OnWiiDspMailboxRead);
    compilation_ = std::move(staged_compilation);
    translated_blocks_ = std::move(staged_table);
    required_executable_bytes_ = required;
    state_ = ppc::PPCState{};
    state_.pc = compilation_.entry_point;
    if (initial_stack_pointer != 0u) state_.gpr[1] = initial_stack_pointer;
    // PowerPC EABI register convention: r13 is _SDA_BASE_ (.sdata/.sbss),
    // while r2 is _SDA2_BASE_ (.sdata2/.sbss2). Keep the profile field names
    // tied to the linker symbols, not to the destination GPR numbers.
    if (small_data_area != 0u) state_.gpr[13] = small_data_area;
    if (small_data_area2 != 0u) state_.gpr[2] = small_data_area2;

    if (config.enable_cnt_hooks) {
        content_store_ = config.content_store;
        dlc_store_ = config.dlc_store;
        const cnt::GuestMemoryAccess access{
            this, &NativeRuntimeSession::ReadGuestMemory,
            &NativeRuntimeSession::WriteGuestMemory};
        try {
            cnt_api_.reset(new cnt::GuestCntApi(*content_store_, access));
            cnt_bridge_.reset(new cnt::CntPpcHookBridge(*cnt_api_));
        } catch (...) {
            Shutdown();
            error = "cannot allocate MM9 CNT runtime services";
            return false;
        }
        cnt_api_->set_dlc_store(config.dlc_store);
        cnt_api_->set_file_table(T->cnt_file_table);
        const bool mm10 = title_profile_ == NativeTitleProfile::Mm10Wrxe;
        if (!cnt_bridge_->Register(hooks_, mm10 ? cnt::kMm10CntEntries
                                                : cnt::kMm9CntEntries, error)) {
            Shutdown();
            error = "cannot register MM9 CNT hooks: " + error;
            return false;
        }
    }

    if (title_profile_ != NativeTitleProfile::Generic) {
        if (!hooks_.Register(T->home_button_bootstrap,
                             &NativeRuntimeSession::DispatchMm9HomeButtonBootstrap,
                             this, error)) {
            Shutdown();
            error = "cannot register MM9 Wii Home Button adaptation: " + error;
            return false;
        }
        const bool mm9 = title_profile_ == NativeTitleProfile::Mm9Wr9e;
        coop_.SetGame(mm9);
        if (config.coop &&
            (!hooks_.Register(mm9 ? MegaCoop::kInputEnd9 : MegaCoop::kInputEnd10, &NativeRuntimeSession::DispatchCoopInput,
                              this, error) ||
             !hooks_.Register(mm9 ? MegaCoop::kStageMark9 : MegaCoop::kStageMark10, &NativeRuntimeSession::DispatchCoopMark,
                              this, error))) {
            Shutdown();
            error = "cannot register the co-op input hook: " + error;
            return false;
        }
        if (!hooks_.Register(T->bta_init,
                             &NativeRuntimeSession::DispatchMm9BtaInit,
                             this, error)) {
            Shutdown();
            error = "cannot register MM9 Bluetooth-init bypass: " + error;
            return false;
        }
        if (!hooks_.Register(T->ai_src_init,
                             &NativeRuntimeSession::DispatchMm9AiSrcInit,
                             this, error)) {
            Shutdown();
            error = "cannot register MM9 AI calibration bypass: " + error;
            return false;
        }
        if (!hooks_.Register(T->ave_i2c_write,
                             &NativeRuntimeSession::DispatchMm9AveI2cWrite,
                             this, error)) {
            Shutdown();
            error = "cannot register MM9 AVE I2C bypass: " + error;
            return false;
        }

        if (!hooks_.Register(T->dvd_new_context,
                             &NativeRuntimeSession::DispatchMm9DvdNewContext,
                             this, error)) {
            Shutdown();
            error = "cannot register MM9 DVD async-context hook: " + error;
            return false;
        }
        const struct {
            std::uint32_t entry;
            ppc::GuestFunctionHookCallback hook;
        } dlc_hooks[] = {{T->dlc_init, &NativeRuntimeSession::DispatchDlcInit},
                         {T->dlc_list, &NativeRuntimeSession::DispatchDlcList},
                         {T->dlc_check, &NativeRuntimeSession::DispatchDlcCheck},
                         {T->dlc_exit, &NativeRuntimeSession::DispatchDlcExit}};
        for (const auto& dlc : dlc_hooks)
            if (!hooks_.Register(dlc.entry, dlc.hook, this, error)) {
                Shutdown();
                error = "cannot register DLC hook: " + error;
                return false;
            }
        // The verified MM9 DVD hook submits the 0x86 request and dispatches
        // the game's completion callback after returning to the guest caller.
    }

    if (title_profile_ != NativeTitleProfile::Generic) {
        bool matches = true;
        for (std::size_t i = 0u; i < sizeof(kMm9DcZeroRangeWords) / 4u; ++i) {
            std::uint32_t word = 0u;
            matches = matches && memory_.Read32(
                T->dc_zero_range + static_cast<std::uint32_t>(i * 4u), word) &&
                word == kMm9DcZeroRangeWords[i];
        }
        // Without an exact match the original translated loop simply runs.
        if (matches && !hooks_.Register(T->dc_zero_range,
                &NativeRuntimeSession::DispatchMm9DcZeroRange, this, error)) {
            Shutdown();
            error = "cannot register MM9 DCZeroRange hook: " + error;
            return false;
        }
        bool lz_matches = true;
        for (std::size_t i = 0u; i < sizeof(kMm9UncompressLzWords) / 4u; ++i) {
            std::uint32_t word = 0u;
            lz_matches = lz_matches && memory_.Read32(
                T->uncompress_lz + static_cast<std::uint32_t>(i * 4u), word) &&
                word == kMm9UncompressLzWords[i];
        }
        if (lz_matches && !hooks_.Register(T->uncompress_lz,
                &NativeRuntimeSession::DispatchMm9UncompressLz, this, error)) {
            Shutdown();
            error = "cannot register MM9 LZ decompression hook: " + error;
            return false;
        }
        bool huffman_matches = true;
        for (std::size_t i = 0u; i < sizeof(kMm9HuffmanLoopWords) / 4u; ++i) {
            std::uint32_t word = 0u;
            huffman_matches = huffman_matches && memory_.Read32(
                T->huffman_loop + static_cast<std::uint32_t>(i * 4u), word) &&
                word == kMm9HuffmanLoopWords[i];
        }
        if (huffman_matches && !hooks_.Register(T->huffman_loop,
                &NativeRuntimeSession::DispatchMm9HuffmanLoop, this, error)) {
            Shutdown();
            error = "cannot register MM9 Huffman loop hook: " + error;
            return false;
        }
        const struct {
            std::uint32_t entry;
            const std::uint32_t* words;
            ppc::GuestFunctionHookCallback hook;
        } remote_hooks[] = {
            {T->kpad_read, T->kpad_read_words,
             &NativeRuntimeSession::DispatchMm9KpadRead},
            {T->wpad_probe, T->wpad_probe_words,
             &NativeRuntimeSession::DispatchMm9WpadProbe}};
        for (const auto& remote : remote_hooks) {
            bool remote_matches = true;
            for (std::uint32_t i = 0u; i < 4u; ++i) {
                std::uint32_t word = 0u;
                remote_matches = remote_matches &&
                    memory_.Read32(remote.entry + i * 4u, word) &&
                    word == remote.words[i];
            }
            if (remote_matches &&
                !hooks_.Register(remote.entry, remote.hook, this, error)) {
                Shutdown();
                error = "cannot register MM9 Wii Remote hook: " + error;
                return false;
            }
        }
        const struct {
            std::uint32_t entry;
            std::uint32_t words[4];
            ppc::GuestFunctionHookCallback hook;
        } draw_hooks[] = {
            {T->draw_order_loop, {T->draw_order_words[0], T->draw_order_words[1],
                                  T->draw_order_words[2], T->draw_order_words[3]},
             &NativeRuntimeSession::DispatchMm9DrawOrderLoop},
            {T->layer_loop, {0x80FF0040u, 0x807E0000u, 0x80870000u, 0x5460073Eu},
             &NativeRuntimeSession::DispatchMm9LayerLoop},
            {T->sprite_loop, {0x801E0808u, 0x7C1B0040u, 0x4180FF78u, 0xBAE1000Cu},
             &NativeRuntimeSession::DispatchMm9SpriteLoop},
            {T->palette_loop, {T->palette_words[0], T->palette_words[1],
                               T->palette_words[2], T->palette_words[3]},
             &NativeRuntimeSession::DispatchMm9PaletteLoop},
            {T->byte_fill_loop, {0x98670000u, 0x7CC44214u, 0x38E70008u, 0x39080008u},
             &NativeRuntimeSession::DispatchMm9ByteFillLoop}};
        for (const std::uint32_t base : {T->save_gpr14, T->restore_gpr14}) {
            const bool save = base == T->save_gpr14;
            bool gpr_matches = true;
            for (std::uint32_t i = 0u; i <= 18u; ++i) {
                const std::uint32_t expected = i == 18u ? 0x4E800020u
                    : (save ? 0x900B0000u : 0x800B0000u) | ((14u + i) << 21u) |
                      ((0u - 4u * (18u - i)) & 0xFFFFu);
                std::uint32_t word = 0u;
                gpr_matches = gpr_matches && memory_.Read32(base + i * 4u, word) &&
                              word == expected;
            }
            for (std::uint32_t i = 0u; gpr_matches && i < 18u; ++i)
                if (!hooks_.Register(base + i * 4u,
                        save ? &NativeRuntimeSession::DispatchMm9SaveGprs
                             : &NativeRuntimeSession::DispatchMm9RestoreGprs, this, error)) {
                    Shutdown();
                    error = "cannot register MM9 register-save hook: " + error;
                    return false;
                }
        }
        for (const auto& draw : draw_hooks) {
            bool draw_matches = true;
            for (std::uint32_t i = 0u; i < 4u; ++i) {
                std::uint32_t word = 0u;
                draw_matches = draw_matches &&
                    memory_.Read32(draw.entry + i * 4u, word) && word == draw.words[i];
            }
            if (draw_matches && !hooks_.Register(draw.entry, draw.hook, this, error)) {
                Shutdown();
                error = "cannot register MM9 draw-loop hook: " + error;
                return false;
            }
        }
        // DR-152: a fifth of all blocks during play are memcpy/memmove copying
        // byte by byte, and uncontended mutexes.
        const struct {
            std::uint32_t entry;
            std::uint32_t words[4];
            ppc::GuestFunctionHookCallback hook;
        } library_hooks[] = {
            {T->tile_loop, {0xA00F0000u, 0x38610018u, 0x809B0048u, 0x5400073Eu},
             &NativeRuntimeSession::DispatchTileLoop},
            {T->sheet, {0x9421FF80u, 0x7C0802A6u, 0x90010084u, 0x39610080u},
             &NativeRuntimeSession::DispatchSheet},
            {T->copy_forward_loop, {0x8D270001u, 0x9D280001u, 0x4200FFF8u, 0x4E800020u},
             &NativeRuntimeSession::DispatchByteCopyLoop},
            {T->copy_backward_loop, {0x8D24FFFFu, 0x9D2CFFFFu, 0x4200FFF8u, 0x4E800020u},
             &NativeRuntimeSession::DispatchByteCopyLoop},
            {T->copy_lines_up, {0xC8240000u, 0xC8440008u, 0xC8640010u, 0xC8840018u},
             &NativeRuntimeSession::DispatchMoveLoop},
            {T->copy_bytes_up, {0x8D240001u, 0x9D280001u, 0x4200FFF8u, 0x4E800020u},
             &NativeRuntimeSession::DispatchMoveLoop},
            {T->copy_lines_down, {0xC824FFF8u, 0xC844FFF0u, 0xC864FFE8u, 0xC884FFE0u},
             &NativeRuntimeSession::DispatchMoveLoop},
            {T->lock_mutex, {0x9421FFE0u, 0x7C0802A6u, 0x90010024u, 0x93E1001Cu},
             &NativeRuntimeSession::DispatchLockMutex},
            {T->unlock_mutex, {0x9421FFE0u, 0x7C0802A6u, 0x90010024u, 0x93E1001Cu},
             &NativeRuntimeSession::DispatchUnlockMutex}};
        for (const auto& library : library_hooks) {
            bool library_matches = true;
            for (std::uint32_t i = 0u; i < 4u; ++i) {
                std::uint32_t word = 0u;
                library_matches = library_matches &&
                    memory_.Read32(library.entry + i * 4u, word) &&
                    word == library.words[i];
            }
            if (library_matches &&
                !hooks_.RegisterOptional(library.entry, library.hook, this, error)) {
                Shutdown();
                error = "cannot register library hook: " + error;
                return false;
            }
        }
        const auto same_words = [this](std::uint32_t entry, const std::uint32_t (&words)[4]) {
            std::uint32_t word = 0u;
            for (std::uint32_t i = 0u; i < 4u; ++i)
                if (!memory_.Read32(entry + i * 4u, word) || word != words[i]) return false;
            return true;
        };
        sound_ = title_profile_ == NativeTitleProfile::Mm9Wr9e ? &kMm9Sound : &kMm10Sound;
        voices_seen_.fill(VoiceSeen{});
        if (same_words(sound_->out_param, sound_->out_param_words) &&
            !hooks_.RegisterOptional(sound_->out_param, &NativeRuntimeSession::DispatchVoiceOutParam, this, error)) {
            Shutdown();
            error = "cannot register voice hook: " + error;
            return false;
        }
        for (const SoundAddresses::SlotLoop& loop : sound_->loops)
            if (loop.entry != 0u && same_words(loop.entry, loop.words) &&
                !hooks_.RegisterOptional(loop.entry, &NativeRuntimeSession::DispatchTrackSlots, this, error)) {
                Shutdown();
                error = "cannot register track loop hook: " + error;
                return false;
            }
        const auto optional = [&](std::uint32_t entry, const std::uint32_t (&words)[4], auto hook) {
            return entry == 0u || !same_words(entry, words) ||
                   hooks_.RegisterOptional(entry, hook, this, error);
        };
        const bool mm9_coop = sound_ == &kMm9Sound;
        const SoundAddresses::VoiceSweep& sweep = sound_->sweep;
        if (!optional(sweep.lists, sweep.list_words, &NativeRuntimeSession::DispatchVoiceSweep) ||
            !optional(sweep.sweep, sweep.sweep_words, &NativeRuntimeSession::DispatchVoiceSweep) ||
            !optional(sound_->push, sound_->push_words, &NativeRuntimeSession::DispatchVoicePush) ||
            (config.coop && !(mm9_coop
                 ? optional(MegaCoop::kLoadSuit9, MegaCoop::kLoadSuitWords9, &NativeRuntimeSession::DispatchCoopSuit) &&
                   optional(MegaCoop::kMakeRoom9.at, MegaCoop::kMakeRoom9.words, &NativeRuntimeSession::DispatchCoopSuit) &&
                   optional(MegaCoop::kPictures9.at, MegaCoop::kPictures9.words, &NativeRuntimeSession::DispatchCoopSuit) &&
                   optional(MegaCoop::kColors9.at, MegaCoop::kColors9.words, &NativeRuntimeSession::DispatchCoopSuit) &&
                   optional(MegaCoop::kSetScene9.at, MegaCoop::kSetScene9.words, &NativeRuntimeSession::DispatchCoopSuit) &&
                   optional(MegaCoop::kSetMode9.at, MegaCoop::kSetMode9.words, &NativeRuntimeSession::DispatchCoopSuit) &&
                  optional(MegaCoop::kSetPose9.at, MegaCoop::kSetPose9.words, &NativeRuntimeSession::DispatchCoopSuit)
                 : optional(MegaCoop::kLoadSuit10, MegaCoop::kLoadSuitWords10, &NativeRuntimeSession::DispatchCoopSuit) &&
                   optional(MegaCoop::kMakeRoom10.at, MegaCoop::kMakeRoom10.words, &NativeRuntimeSession::DispatchCoopSuit) &&
                   optional(MegaCoop::kPictures10.at, MegaCoop::kPictures10.words, &NativeRuntimeSession::DispatchCoopSuit) &&
                   optional(MegaCoop::kColors10.at, MegaCoop::kColors10.words, &NativeRuntimeSession::DispatchCoopSuit) &&
                   optional(MegaCoop::kSetScene10.at, MegaCoop::kSetScene10.words, &NativeRuntimeSession::DispatchCoopSuit) &&
                   optional(MegaCoop::kSetMode10.at, MegaCoop::kSetMode10.words, &NativeRuntimeSession::DispatchCoopSuit) &&
                  optional(MegaCoop::kSetPose10.at, MegaCoop::kSetPose10.words, &NativeRuntimeSession::DispatchCoopSuit)))) {
            Shutdown();
            error = "cannot register voice loop hook: " + error;
            return false;
        }
        for (std::uint32_t l = 0u; l < 5u; ++l) {
            const std::uint32_t entry = T->cache_loops[l];
            std::uint32_t cache = 0u, add = 0u, branch = 0u;
            if (!memory_.Read32(entry, cache) || cache != kCacheLoopWords[l] ||
                !memory_.Read32(entry + 4u, add) || add != 0x38630020u ||
                !memory_.Read32(entry + 8u, branch) || branch != 0x4200FFF8u)
                continue;
            if (!hooks_.Register(entry,
                    &NativeRuntimeSession::DispatchMm9CacheLoop, this, error)) {
                Shutdown();
                error = "cannot register MM9 cache-loop hook: " + error;
                return false;
            }
        }
    }

    linked_image_ = precompiled_mode && config.precompiled_linked;
    if (linked_image_ && config.precompiled_no_link != nullptr)
        no_link_entries_.assign(config.precompiled_no_link,
                                config.precompiled_no_link + config.precompiled_no_link_count);
    std::sort(no_link_entries_.begin(), no_link_entries_.end());
    prepared_ = true;
    active_ = false;
    error.clear();
    return true;
}

bool NativeRuntimeSession::IsWatchedPc(std::uint32_t pc) const noexcept {
    return pc == T->os_idle_loop || (pc >= T->list_walk_begin && pc <= T->list_walk_end) ||
           (pc >= T->dvd_trace_begin && pc <= T->dvd_trace_end) || pc == T->ioctl_trace ||
           pc == T->dvd_ioctl_callback;
}

std::vector<std::uint32_t> NativeRuntimeSession::DispatcherOnlyEntries() const {
    std::vector<std::uint32_t> entries;
    if (translated_blocks_ == nullptr || title_profile_ == NativeTitleProfile::Generic)
        return entries;
    std::vector<std::uint32_t> hooked;
    for (std::size_t i = 0u; i < hooks_.Size(); ++i) hooked.push_back(hooks_.Entry(i));
    std::sort(hooked.begin(), hooked.end());
    for (const ppc::TranslatedBlock& block : translated_blocks_->Blocks())
        if (IsWatchedPc(block.guest_start) ||
            std::binary_search(hooked.begin(), hooked.end(), block.guest_start))
            entries.push_back(block.guest_start);
    return entries;
}

bool NativeRuntimeSession::Activate(std::string& error) {
    error.clear();
    if (!prepared_ || translated_blocks_ == nullptr ||
        !translated_blocks_->IsFinalized()) {
        error = "native runtime must be prepared before activation";
        return false;
    }
    if (active_) {
        error.clear();
        return true;
    }
    if (content_store_ != nullptr &&
        (!content_store_->mounted() ||
         content_store_->title_id() != T->title_id)) {
        error = "MM9 base CNT content store was unmounted or changed after preparation";
        return false;
    }

    // Bind into a scratch architectural state so a 64-bit host or an invalid
    // callback address cannot leave a half-configured live PPC state.
    ppc::PPCState staged = state_;
    if (!BindPPCGuestMemory(staged, memory_, error))
        return false;
    if (!ppc::BindIntegerRuntimeCallback(staged, error))
        return false;
    if (!BindPPCFloatingRuntime(staged, memory_, error))
        return false;
    if (!ppc::BindPPCExceptionCallbacks(staged, error))
        return false;

    translated_blocks_->SetLinked(linked_image_);
    if (linked_image_) {
        links_enabled_ = title_profile_ != NativeTitleProfile::Generic;
        for (const std::uint32_t entry : DispatcherOnlyEntries())
            links_enabled_ = links_enabled_ &&
                std::binary_search(no_link_entries_.begin(), no_link_entries_.end(), entry);
        link_cache_.assign(ppc::kLinkCacheEntries, ppc::LinkCacheEntry{});
        staged.link_cache = static_cast<std::uint32_t>(
            reinterpret_cast<std::uintptr_t>(link_cache_.data()));
    }
    staged.link_budget = 0u;
    state_ = staged;
    timebase_host_anchor_ns_ = HostClockNow();
    timebase_nanosecond_remainder_ = 0u;
    active_ = true;
    error.clear();
    return true;
}

std::uint64_t NativeRuntimeSession::HostClockFrequency() noexcept { return kHostClockHz; }

void NativeRuntimeSession::SetWiiPadState(std::size_t port,
                                          const WiiPadState& state) noexcept {
    memory_.SetWiiPadState(port, state);
    if (port != 0u) return;
    // DR-150: the game reads the remote once per picture. Remember buttons
    // pressed between two reads, as the remote's own sample queue does;
    // otherwise a tap shorter than a picture is never seen.
    const std::uint32_t now = state.connected ? WiiRemoteButtons(state) : 0u;
    if (!state.connected) mm9_remote_pressed_ = 0u;
    else if (mm9_remote_reads_ != 0u) {
        const std::uint32_t fresh = now & ~mm9_remote_published_;
        if (fresh != 0u && mm9_remote_pressed_ == 0u)
            input_latency_.press_clock = HostClockNow();
        mm9_remote_pressed_ |= fresh;
    }
    mm9_remote_published_ = now;
}

// DR-151: the sound chip plays in real time while the guest hands over command
// lists at its own pace. Between two lists keep the voices sounding as the last
// one left them. Voice blocks are only written by the guest's audio interrupt,
// so leave them alone while interrupts are off.
bool NativeRuntimeSession::ContinueAudio() noexcept {
    return ppc::ExternalInterruptsEnabled(state_) && dsp_ax_hle_.Continue(memory_);
}

void NativeRuntimeSession::OnAudioDmaPcm(void* context, const std::int16_t* samples,
                                         std::size_t frames, std::uint32_t rate) noexcept {
    // Once AX mixes, its output goes to the host directly; the DMA buffers hold
    // the same samples again.
    auto* session = static_cast<NativeRuntimeSession*>(context);
    if (session->pcm_sink_ != nullptr && !session->dsp_ax_hle_.ax_active())
        session->pcm_sink_(session->pcm_sink_context_, samples, frames, rate);
}

std::uint64_t NativeRuntimeSession::MaxTicksPerBlock(
    NativeTitleProfile profile, std::uint32_t pc) noexcept {
    if (profile == NativeTitleProfile::Generic)
        return ~std::uint64_t{0u};
    return pc == AddressesOf(profile).os_idle_loop ? kMm9MaxIdleTicksPerBlock : kMm9MaxTicksPerBlock;
}

std::uint32_t NativeRuntimeSession::IdleWaitSkipTicks(
    NativeTitleProfile profile, std::uint32_t pc) noexcept {
    if (profile == NativeTitleProfile::Generic)
        return 0u;
    if (pc == AddressesOf(profile).ai_clock_wait_poll)
        return kMm9AiClockWaitSkipTicks;
    return 0u;
}

bool NativeRuntimeSession::EmulateMm9ExternalInterruptVector(
    GuestMemory& memory, ppc::PPCState& state, std::string& error) {
    error.clear();
    if (state.exception_pending == 0u ||
        state.exception_kind != static_cast<std::uint32_t>(
            ppc::PPCExceptionKind::ExternalInterrupt) ||
        state.exception_vector != kMm9ExternalVector ||
        state.pc != kMm9ExternalVector) {
        error = "MM9 external-vector emulation requires a pending low 0x500 external interrupt";
        return false;
    }

    // Validate only the installed 0x500 vector copy. OSExceptionInit uses the
    // source template as patch scratch, so its final contents are not a stable
    // validation target. The copied vector's `li r3, 4` identifies exception 4.
    for (std::size_t i = 0; i < sizeof(kMm9ExceptionVectorWords) /
                                      sizeof(kMm9ExceptionVectorWords[0]); ++i) {
        const std::uint32_t offset = static_cast<std::uint32_t>(i * 4u);
        std::uint32_t installed_word = 0u;
        if (!memory.Read32(kMm9ExternalVector + offset, installed_word)) {
            error = "MM9 installed low-memory 0x500 vector copy is not mapped";
            return false;
        }
        const bool patch_site = i == (kMm9VectorNumberWordOffset / 4u);
        const std::uint32_t expected_installed = patch_site
            ? (kMm9ExceptionVectorWords[i] | kMm9VectorNumber)
            : i == 30u ? 0x3CA00000u | ((T->default_exception_handler + 0x8000u) >> 16u)
            : i == 31u ? 0x38A50000u | (T->default_exception_handler & 0xFFFFu)
            : kMm9ExceptionVectorWords[i];
        if (installed_word != expected_installed) {
            error = "guest-installed 0x500 vector differs from the WR9E template or has the wrong exception number";
            return false;
        }
    }

    std::uint32_t exception_context = 0u;
    std::uint32_t handler_context = 0u;
    if (!memory.Read32(kMm9ExceptionContextPointer, exception_context) ||
        !memory.Read32(kMm9CurrentContextPointer, handler_context) ||
        exception_context == 0u || handler_context == 0u ||
        (exception_context & 3u) != 0u || (handler_context & 3u) != 0u ||
        !memory.IsMappedRange(exception_context, kMm9ContextSaveBytes) ||
        !memory.IsMappedRange(handler_context, kMm9HandlerContextBytes)) {
        error = "MM9 exception context pointers at physical 0xC0/0xD4 are null, unaligned, or unmapped";
        return false;
    }

    std::uint16_t context_flags = 0u;
    if (!memory.Read16(exception_context + 0x1A2u, context_flags)) {
        error = "cannot read the MM9 OSContext state flags";
        return false;
    }

    const std::uint32_t saved_srr0 = state.srr0;
    const std::uint32_t saved_srr1 = state.srr1;
    const std::uint32_t saved_gpr3 = state.gpr[3];
    const std::uint32_t saved_gpr4 = state.gpr[4];
    const std::uint32_t saved_gpr5 = state.gpr[5];
    const std::uint32_t saved_cr = state.cr;
    const std::uint32_t saved_lr = state.lr;
    const std::uint32_t saved_ctr = state.ctr;
    const std::uint32_t saved_xer = state.xer;

    // The vector's bne reaches the handler-table lookup when saved SRR1 bit 1
    // is set. A clear bit falls through to the SDK default handler.
    const bool use_default_handler =
        (saved_srr1 & kMsrVectorHandlerLookupBit) == 0u;
    std::uint32_t handler = T->default_exception_handler;
    if (!use_default_handler) {
        const std::uint32_t table_entry = kMm9ExceptionTable +
            (kMm9VectorNumber * sizeof(std::uint32_t));
        if (!memory.Read32(table_entry, handler) || handler == 0u ||
            (handler & 3u) != 0u || !memory.IsMappedRange(handler, 4u)) {
            error = "MM9 external interrupt handler table entry 4 is invalid or unmapped";
            return false;
        }
    }
    if (!memory.IsMappedRange(T->default_exception_handler, 4u)) {
        error = "MM9 default exception handler is not present in the DOL image";
        return false;
    }

    if (!memory.Write32(exception_context + 0x0Cu, saved_gpr3) ||
        !memory.Write32(exception_context + 0x10u, saved_gpr4) ||
        !memory.Write32(exception_context + 0x14u, saved_gpr5) ||
        !memory.Write16(exception_context + 0x1A2u,
                        static_cast<std::uint16_t>(context_flags | 0x0002u)) ||
        !memory.Write32(exception_context + 0x80u, saved_cr) ||
        !memory.Write32(exception_context + 0x84u, saved_lr) ||
        !memory.Write32(exception_context + 0x88u, saved_ctr) ||
        !memory.Write32(exception_context + 0x8Cu, saved_xer) ||
        !memory.Write32(exception_context + 0x198u, saved_srr0) ||
        !memory.Write32(exception_context + 0x19Cu, saved_srr1)) {
        error = "failed while saving guest state into the MM9 OSContext";
        return false;
    }

    // Equivalent of the vector's final sequence: r3=4, r4=*(0xD4),
    // r5=OSExceptionTable[4] (or the SDK default), SRR0=r5, SRR1=MSR|0x30, rfi.
    state.gpr[3] = kMm9VectorNumber;
    state.gpr[4] = handler_context;
    state.gpr[5] = handler;
    // The vector's `rlwinm.` updates CR0 from the tested SRR1 bit. A clear
    // bit produces EQ and selects the default handler; a set bit produces GT
    // and takes the table-lookup branch.
    const std::uint32_t cr0 = use_default_handler
        ? 0x2u : 0x4u; // EQ when zero; GT when nonzero.
    const std::uint32_t xer_so = (saved_xer >> 31u) & 1u;
    state.cr = (state.cr & 0x0FFFFFFFu) | ((cr0 | xer_so) << 28u);
    state.srr0 = handler;
    state.srr1 = state.msr | kMsrInstructionRelocation | kMsrDataRelocation;
    ppc::ExecuteReturnFromInterrupt(state, kMm9ExternalVector + 0x94u);
    if (state.exception_pending != 0u || state.pc != handler) {
        error = "MM9 external-vector rfi did not enter the selected guest handler";
        return false;
    }
    return true;
}

// OSInterruptInit installs a guest-owned table pointer at this SDA global.
// Wait for that initialization before injecting any Wii device interrupt:
// the retail dispatcher assumes the pointer is valid and will otherwise
// index address 0x00000000 + interrupt_number * 4, treating unrelated low
// memory as callback pointers (the observed 0x38A00040 branch target).
bool NativeRuntimeSession::IsMm9InterruptHandlerTableReady(
    const GuestMemory& memory, std::uint32_t& table_base) noexcept {
    table_base = 0u;
    if (!memory.Read32(T->interrupt_table_pointer, table_base) ||
        table_base == 0u || (table_base & 3u) != 0u) {
        table_base = 0u;
        return false;
    }

    const std::uint64_t table_end =
        static_cast<std::uint64_t>(table_base) +
        kMm9InterruptHandlerTableBytes;
    const bool in_mem1 = table_base >= 0x80000000u &&
                         table_end <= 0x81800000ull;
    const bool in_mem2 = table_base >= 0x90000000u &&
                         table_end <= 0x94000000ull;
    if ((!in_mem1 && !in_mem2) ||
        !memory.IsMappedRange(table_base, kMm9InterruptHandlerTableBytes)) {
        table_base = 0u;
        return false;
    }
    return true;
}

bool NativeRuntimeSession::TakeWiiIpcRequest(
    std::uint32_t& request_address) noexcept
{
    return memory_.TakeWiiIpcRequest(request_address);
}

bool NativeRuntimeSession::AcknowledgeWiiIpcRequest() noexcept
{
    return memory_.AcknowledgeWiiIpcRequest();
}

bool NativeRuntimeSession::PostWiiIpcReply(
    std::uint32_t reply_address) noexcept
{
    return memory_.PostWiiIpcReply(reply_address);
}

bool NativeRuntimeSession::WiiIpcInterruptPending() const noexcept
{
    return memory_.WiiIpcInterruptPending();
}

bool NativeRuntimeSession::WiiSiInterruptPending() const noexcept
{
    return memory_.WiiSiInterruptPending();
}

bool NativeRuntimeSession::SeedMm9DvdContextPool(
    GuestMemory& memory, std::string& error) {
    error.clear();
    constexpr std::uint32_t kSlotBytes = 0x20u;
    constexpr std::uint32_t kSlotCount = 4u;
    if (!memory.IsMappedRange(T->dvd_context_pool,
                              kSlotBytes * kSlotCount)) {
        error = "DVD context pool is outside mapped guest memory";
        return false;
    }

    for (std::uint32_t index = 0u; index < kSlotCount; ++index) {
        const std::uint32_t slot = T->dvd_context_pool + index * kSlotBytes;
        std::uint32_t owner = 0u;
        std::uint32_t state_word = 0u;
        std::uint32_t magic = 0u;
        std::uint32_t context_id = 0u;
        std::uint8_t in_use = 0u;
        if (!memory.Read32(slot, owner) ||
            !memory.Read32(slot + 4u, state_word) ||
            !memory.Read8(slot + 8u, in_use) ||
            !memory.Read32(slot + 12u, magic) ||
            !memory.Read32(slot + 16u, context_id)) {
            error = "cannot read DVD context slot during initialization";
            return false;
        }

        if (magic == kMm9DvdContextMagic) {
            // DVDLowInit assigns each 0x20-byte slot its ordinal at +0x10.
            // A pristine idle slot may safely have that invariant restored;
            // an active context must remain entirely guest-owned.
            if (owner == 0u && state_word == 0u && in_use == 0u &&
                context_id != index &&
                !memory.Write32(slot + 16u, index)) {
                error = "cannot restore idle DVD context ordinal";
                return false;
            }
            continue;
        }
        if (owner != 0u || state_word != 0u || in_use != 0u || magic != 0u) {
            error = "DVD context slot contains nonzero state without the retail magic";
            return false;
        }
        if (!memory.Write32(slot, 0u) ||
            !memory.Write32(slot + 4u, 0u) ||
            !memory.Write8(slot + 8u, 0u) ||
            !memory.Write32(slot + 12u, kMm9DvdContextMagic) ||
            !memory.Write32(slot + 16u, index)) {
            error = "cannot seed pristine DVD context slot";
            return false;
        }
    }
    error.clear();
    return true;
}

bool NativeRuntimeSession::DispatchMm9HomeButtonBootstrap(
    ppc::PPCState& state, void* context, std::string& error) {
    if (context == nullptr) {
        error = "MM9 Home Button bootstrap hook has no runtime session";
        return false;
    }
    auto* session = static_cast<NativeRuntimeSession*>(context);
    if (session->title_profile_ == NativeTitleProfile::Generic) {
        error = "MM9 Home Button adaptation called outside the WR9E profile";
        return false;
    }
    if (state.lr == 0u || (state.lr & 3u) != 0u ||
        !session->memory_.IsMappedRange(state.lr, 4u) ||
        !session->memory_.IsMappedRange(T->home_button_state, 6u)) {
        error = "MM9 Home Button bootstrap has an invalid return or state address";
        return false;
    }

    // Retail code sets GQR2-GQR5 before loading the Wii system Home Button
    // assets. Those quantization settings are independent of the HBM overlay
    // and remain visible to the guest after this platform adaptation.
    state.gqr[2] = 0x00040004u;
    state.gqr[3] = 0x00050005u;
    state.gqr[4] = 0x00060006u;
    state.gqr[5] = 0x00070007u;

    // The original bootstrap clears HBM state bytes 0..5 after initializing
    // its two resource objects. With native 3DS HOME handling, leave the Wii
    // overlay inactive rather than passing absent console assets into TPL_Open.
    for (std::uint32_t offset = 0u; offset < 6u; ++offset) {
        if (!session->memory_.Write8(T->home_button_state + offset, 0u)) {
            error = "cannot clear MM9 Wii Home Button state";
            return false;
        }
    }

    ++session->mm9_home_button_bootstraps_bypassed_;
    state.pc = state.lr;
    error.clear();
    return true;
}

bool NativeRuntimeSession::DispatchMm9BtaInit(
    ppc::PPCState& state, void* context, std::string& error) {
    if (context == nullptr) {
        error = "MM9 BTA_Init hook has no runtime session";
        return false;
    }
    auto* session = static_cast<NativeRuntimeSession*>(context);
    if (session->title_profile_ == NativeTitleProfile::Generic) {
        error = "MM9 BTA_Init bypass called outside the verified WR9E profile";
        return false;
    }
    if (state.lr == 0u || (state.lr & 3u) != 0u ||
        !session->memory_.IsMappedRange(state.lr, 4u)) {
        error = "MM9 BTA_Init has an invalid return address";
        return false;
    }
    // No Broadcom/Wii Bluetooth HCI device exists on New 3DS. Returning the
    // no-adapter status lets the retail WPAD/KPAD stack remain initialized
    // with no connected Wii Remote instead of waiting for an HCI event.
    // MM10 (DR-152): that status also makes WPADInit skip its own channel
    // tables, and WPADSetDataFormat then follows a null table into the
    // exception vector at 0x900. Reporting success runs the library's own
    // set-up, which marks every channel "not connected"; no event follows.
    state.gpr[3] =
        session->title_profile_ == NativeTitleProfile::Mm10Wrxe ? 1u : 0u;
    state.pc = state.lr;
    error.clear();
    return true;
}

bool NativeRuntimeSession::DispatchMm9AiSrcInit(
    ppc::PPCState& state, void* context, std::string& error) {
    auto* session = static_cast<NativeRuntimeSession*>(context);
    if (session == nullptr ||
        session->title_profile_ == NativeTitleProfile::Generic) {
        error = "MM9 AI calibration bypass is only valid for the WR9E profile";
        return false;
    }
    if (state.lr == 0u || (state.lr & 3u) != 0u ||
        !session->memory_.IsMappedRange(state.lr, 4u)) {
        error = "MM9 AI calibration bypass has an invalid return address";
        return false;
    }
    // The retail loop only accepts timings from real Wii audio hardware and
    // retries forever otherwise. Leave AI_CR as the routine does on exit:
    // playback stopped, rate select clear, sample counter reset.
    std::uint32_t control = 0u;
    if (!session->memory_.Read32(0xCD006C00u, control) ||
        !session->memory_.Write32(0xCD006C00u, (control & ~0x03u) | 0x20u)) {
        error = "MM9 AI calibration bypass cannot access AI_CR";
        return false;
    }
    state.pc = state.lr;
    error.clear();
    return true;
}

bool NativeRuntimeSession::DispatchMm9CacheLoop(
    ppc::PPCState& state, void*, std::string& error) {
    // Continue at the instruction after bdnz; the rest of the function,
    // including DCFlushRange's `sc`, still runs as translated guest code.
    state.gpr[3] += state.ctr * 32u;
    state.ctr = 0u;
    state.pc += 12u;
    error.clear();
    return true;
}

std::uint32_t NativeRuntimeSession::WiiRemoteButtons(
    const WiiPadState& pad) noexcept {
    // Held sideways: screen up is the remote's right, and so on. The face
    // buttons follow the game's own Classic Controller table (0x80274C6C):
    // A/Y act as "2" and B/X as "1".
    std::uint32_t held = 0u;
    if ((pad.buttons & 0x0008u) != 0u || pad.stick_y > 192u) held |= 0x0002u;
    if ((pad.buttons & 0x0004u) != 0u || pad.stick_y < 64u) held |= 0x0001u;
    if ((pad.buttons & 0x0001u) != 0u || pad.stick_x < 64u) held |= 0x0008u;
    if ((pad.buttons & 0x0002u) != 0u || pad.stick_x > 192u) held |= 0x0004u;
    if ((pad.buttons & 0x0900u) != 0u) held |= 0x0100u;  // A, Y -> 2
    if ((pad.buttons & 0x0600u) != 0u) held |= 0x0200u;  // B, X -> 1
    if ((pad.buttons & 0x1000u) != 0u) held |= 0x0010u;  // Start -> +
    if ((pad.buttons & 0x0010u) != 0u) held |= 0x1000u;  // Z -> -
    return held;
}

bool NativeRuntimeSession::DispatchCoopInput(
    ppc::PPCState& state, void* context, std::string& error) {
    auto* session = static_cast<NativeRuntimeSession*>(context);
    if (session->input_poll_ != nullptr) session->input_poll_(session->input_poll_context_);
    session->coop_.SetButtons(WiiRemoteButtons(session->memory_.wii_pad_state(0u)),
                              WiiRemoteButtons(session->memory_.wii_pad_state(1u)));
    session->coop_.OnInputEnd(state, session->memory_);
    error.clear();
    return true;
}

bool NativeRuntimeSession::DispatchCoopMark(
    ppc::PPCState& state, void* context, std::string& error) {
    auto* session = static_cast<NativeRuntimeSession*>(context);
    session->coop_.OnStageMark(state, session->memory_);
    error.clear();
    return true;
}

bool NativeRuntimeSession::DispatchCoopSuit(
    ppc::PPCState& state, void* context, std::string& error) {
    auto* session = static_cast<NativeRuntimeSession*>(context);
    MegaCoop& coop = session->coop_;
    switch (state.pc) {
    case MegaCoop::kMakeRoom9.at: case MegaCoop::kMakeRoom10.at: coop.MakeRoom(state, session->memory_); break;
    case MegaCoop::kPictures9.at: case MegaCoop::kPictures10.at: coop.ChoosePictures(state, session->memory_); break;
    case MegaCoop::kColors9.at: case MegaCoop::kColors10.at: coop.ChooseColors(state, session->memory_); break;
    case MegaCoop::kSetPose9.at: case MegaCoop::kSetPose10.at: coop.SetPose(state, session->memory_); break;
    case MegaCoop::kSetScene9.at: case MegaCoop::kSetScene10.at: coop.SetScene(state, session->memory_); break;
    case MegaCoop::kSetMode9.at: case MegaCoop::kSetMode10.at: 
        coop.SetMode(state, session->memory_);
        if (coop.unsaved() && session->save_status_ != nullptr) session->save_status_->hold = true;
        break;
    default: coop.LoadSuit(state, session->memory_); break;
    }
    error.clear();
    return true;
}

bool NativeRuntimeSession::DispatchMm9KpadRead(
    ppc::PPCState& state, void* context, std::string& error) {
    if (context == nullptr) {
        error = "MM9 KPADRead hook has no runtime session";
        return false;
    }
    auto* session = static_cast<NativeRuntimeSession*>(context);
    const std::uint32_t samples = state.gpr[4];
    // DR-151: sample the buttons now, not whenever the host loop last did.
    if (session->input_poll_ != nullptr) session->input_poll_(session->input_poll_context_);
    const WiiPadState pad = session->memory_.wii_pad_state(0u);
    std::uint32_t count = 0u;
    if (state.gpr[3] == 0u && pad.connected && samples != 0u && state.gpr[5] != 0u) {
        // One KPADStatus: hold, trig, release, then motion and pointer data
        // that stay zero, with dev_type (0x5C) and wpad_err (0x5D) zero for a
        // healthy core remote.
        session->coop_.Watch(session->memory_);
        const bool follows = session->coop_.follows();
        const std::uint32_t pressed = follows ? 0u : session->mm9_remote_pressed_;
        const std::uint32_t held =
            follows ? session->coop_.Steer(session->memory_, WiiRemoteButtons(pad))
                    : session->coop_.Allowed(WiiRemoteButtons(pad) | pressed);
        const std::uint32_t before = session->mm9_remote_held_;
        const std::uint32_t trigger = (held & ~before) | session->coop_.Allowed(pressed);
        bool ok = session->memory_.IsMappedRange(samples, T->kpad_status_bytes);
        for (std::uint32_t at = 12u; ok && at < T->kpad_status_bytes; at += 4u)
            ok = session->memory_.Write32(samples + at, 0u);
        ok = ok && session->memory_.Write32(samples, held) &&
             session->memory_.Write32(samples + 4u, trigger) &&
             session->memory_.Write32(samples + 8u, before & (~held | pressed));
        if (!ok) {
            error = "MM9 KPADRead destination is unmapped";
            return false;
        }
        session->mm9_remote_held_ = held;
        session->mm9_remote_pressed_ = 0u;
        ++session->mm9_remote_reads_;
        if (trigger != 0u) ++session->mm9_remote_presses_;
        if (pressed != 0u) {
            NativeInputLatency& latency = session->input_latency_;
            const std::uint64_t waited = HostClockNow() - latency.press_clock;
            ++latency.presses;
            latency.total += waited;
            latency.worst = std::max(latency.worst, waited);
        }
        count = 1u;
    }
    state.gpr[3] = count;
    state.pc = state.lr & ~std::uint32_t{3u};
    error.clear();
    return true;
}

bool NativeRuntimeSession::DispatchMm9WpadProbe(
    ppc::PPCState& state, void* context, std::string& error) {
    if (context == nullptr) {
        error = "MM9 WPADProbe hook has no runtime session";
        return false;
    }
    auto* session = static_cast<NativeRuntimeSession*>(context);
    const bool present = state.gpr[3] == 0u &&
                         session->memory_.wii_pad_state(0u).connected;
    // Type 0 is a remote without an extension; 0xFD means not found.
    if (state.gpr[4] != 0u &&
        !session->memory_.Write32(state.gpr[4], present ? 0u : 0xFDu)) {
        error = "MM9 WPADProbe type pointer is unmapped";
        return false;
    }
    state.gpr[3] = present ? 0u : 0xFFFFFFFFu;
    state.pc = state.lr & ~std::uint32_t{3u};
    error.clear();
    return true;
}

namespace {

// 0x800E6D44..0x800E6D74: does this layer draw at this priority?
bool Mm9LayerDraws(const GuestMemory& memory, std::uint32_t registers,
                   std::uint32_t control, std::uint32_t priority,
                   bool& draws) noexcept {
    std::uint32_t enabled = 0u;
    std::uint16_t order = 0u;
    draws = false;
    if (!memory.Load32(registers, enabled)) return false;
    if (((enabled >> 8u) & control & 0xFu) == 0u) return true;
    const std::uint32_t index = static_cast<std::uint32_t>(
        static_cast<std::int32_t>(control) >> 4);
    if (!memory.Load16(registers + index * 2u + 8u, order)) return false;
    draws = (order & 3u) == priority;
    return true;
}

// 0x800E7B20..0x800E7B54: a sprite covers lines first .. first+height-1.
struct Mm9SpriteLines {
    std::uint32_t priority;
    std::int32_t first;
    std::int32_t height;
};

bool ReadMm9Sprite(const GuestMemory& memory, std::uint32_t address,
                   Mm9SpriteLines& sprite) noexcept {
    std::uint32_t shape = 0u, place = 0u;
    if (!memory.Load32(address, shape) || !memory.Load32(address + 4u, place))
        return false;
    sprite.priority = shape & 3u;
    sprite.height = std::int32_t{1} << (((shape >> 5u) & 7u) + 3u);
    // The top ten bits, signed: rlwinm r3,r4,11,21,21 picks bit 31.
    sprite.first = static_cast<std::int32_t>(place >> 22u) -
                   static_cast<std::int32_t>((place >> 31u) << 10u);
    return true;
}

} // namespace

bool NativeRuntimeSession::DispatchMm9DrawOrderLoop(
    ppc::PPCState& state, void* context, std::string& error) {
    if (context == nullptr) {
        error = "MM9 draw-order hook has no runtime session";
        return false;
    }
    auto& memory = static_cast<NativeRuntimeSession*>(context)->memory_;
    const std::uint32_t line = state.gpr[31];
    const std::uint32_t priority = state.gpr[30];
    if (line >= kMm9DrawLines || priority > 3u) {
        error = "MM9 draw-order hook has an invalid line or priority";
        return false;
    }
    if (static_cast<NativeRuntimeSession*>(context)->DrawLines(state)) {
        error.clear();
        return true;
    }
    // Steps run by line, then from priority 3 down to 0. Find the first one,
    // from here on, with a layer or sprite that draws.
    constexpr std::uint32_t kEnd = kMm9DrawLines * 4u;
    const std::uint32_t now = line * 4u + (3u - priority);
    std::uint32_t next = kEnd;
    std::uint32_t registers = 0u, sprite = 0u, sprite_end = 0u;
    bool ok = memory.Load32(T->layer_state + 0x40u, registers) &&
              memory.Load32(T->sprite_state + 0x808u, sprite_end) &&
              memory.Load32(T->sprite_state + 0x80Cu, sprite);
    for (std::uint32_t layer = 0u; ok && layer < 4u; ++layer) {
        std::uint32_t control = 0u;
        ok = memory.Load32(T->layer_control + layer * 4u, control);
        for (std::uint32_t p = 0u; ok && p < 4u; ++p) {
            bool draws = false;
            ok = Mm9LayerDraws(memory, registers, control, p, draws);
            if (!draws) continue;
            std::uint32_t step = line * 4u + (3u - p);
            if (step < now) step += 4u;
            next = std::min(next, step);
        }
    }
    ok = ok && (sprite >= sprite_end ||
                (sprite_end - sprite) / 8u <= kMm9MaxSprites);
    for (; ok && next != now && sprite < sprite_end; sprite += 8u) {
        Mm9SpriteLines lines{};
        ok = ReadMm9Sprite(memory, sprite, lines);
        std::int32_t at = std::max(lines.first, static_cast<std::int32_t>(line));
        if (at == static_cast<std::int32_t>(line) && lines.priority > priority) ++at;
        if (at - lines.first < lines.height)
            next = std::min(next, static_cast<std::uint32_t>(at) * 4u +
                                      (3u - lines.priority));
    }
    // Each new line starts by clearing its sprite count (0x800E7D2C).
    const std::uint32_t next_line = next / 4u;
    if (ok && next_line != line) ok = memory.Store32(T->line_sprite_count, 0u);
    if (!ok) {
        error = "MM9 draw-order hook could not read the layer or sprite state";
        return false;
    }
    state.gpr[31] = next_line;
    if (next >= kEnd) {
        state.gpr[31] = kMm9DrawLines;
        state.gpr[30] = 0xFFFFFFFFu;
        state.pc = T->draw_order_done;
    } else {
        // Enter the guest's layer routine exactly as 0x800E7340 does.
        state.gpr[30] = 3u - (next & 3u);
        state.gpr[3] = state.gpr[31];
        state.gpr[4] = state.gpr[30];
        state.lr = T->draw_order_loop + 0xCu;
        state.pc = T->layer_routine;
    }
    error.clear();
    return true;
}

namespace {
// Offsets in the graphics library's state, the same in both games.
constexpr std::uint32_t kGxReady = 0u;          // 0: a draw must first flush vertices
constexpr std::uint32_t kGxBpSent = 2u;         // u16
constexpr std::uint32_t kGxTextureRegions = 600u;
constexpr std::uint32_t kGxPaletteCallback = 1308u;
constexpr std::uint32_t kGxTextureImage0 = 1380u;
constexpr std::uint32_t kGxTextureMode0 = 1412u;
constexpr std::uint32_t kGxDirty = 1532u;

// Commands for the graphics processor, built in one piece.
struct GxCommands {
    std::uint8_t bytes[1024];
    std::size_t used{};
    void U8(std::uint32_t v) noexcept { bytes[used++] = static_cast<std::uint8_t>(v); }
    void U16(std::uint32_t v) noexcept { U8(v >> 8u); U8(v); }
    void Bp(std::uint32_t reg, std::uint32_t value) noexcept {
        U8(0x61u);
        U8(reg);
        U8(value >> 16u);
        U16(value);
    }
};
} // namespace

namespace {
// Two sums over whole words; any change of a tile, its picture or a colour shows.
void SumWords(const std::uint8_t* data, std::size_t bytes, std::uint32_t (&sum)[2]) noexcept
{
    std::uint32_t a = sum[0], b = sum[1];
    for (std::size_t i = 0u; i + 8u <= bytes; i += 8u) {
        std::uint32_t w[2];
        std::memcpy(w, data + i, 8u);
        a = (a ^ w[0]) * 0x01000193u;
        b = (b + w[1]) * 0x85EBCA6Bu;
        a ^= b >> 15u;
        b ^= a >> 13u;
    }
    sum[0] = a;
    sum[1] = b;
}
} // namespace

// V14: the routine at 0x800E6FC8 (MM10 0x80021B50) draws such a sheet, for every picture,
// although its tiles change only when the stage scrolls on by one or something moves.
// While all it is made of stays the same, the finished one is used again.
bool NativeRuntimeSession::DispatchSheet(
    ppc::PPCState& state, void* context, std::string& error) {
    error.clear();
    auto& session = *static_cast<NativeRuntimeSession*>(context);
    const auto& memory = session.memory_;
    const auto& r = state.gpr;
    ++session.sheet_calls_;
    Sheet* sheet = nullptr;
    for (Sheet& s : session.sheets_)
        if (s.at == r[3]) sheet = &s;
    if (sheet == nullptr) {
        sheet = &*std::min_element(session.sheets_.begin(), session.sheets_.end(),
                                   [&](const Sheet& a, const Sheet& b) {
                                       return session.sheet_calls_ - a.seen > session.sheet_calls_ - b.seen;
                                   });
        *sheet = Sheet{};
        sheet->at = r[3];
    }
    const auto draw = [&] { ++session.sheet_stats_.drawn; return false; };
    const bool lately = session.sheet_calls_ - sheet->seen <= 16u;
    sheet->seen = session.sheet_calls_;
    const std::uint32_t width = r[6], height = r[7];
    constexpr std::uint32_t kTiles = 256u * 256u / 2u;
    std::uint32_t sum[2] = {width * 31u + height, r[4] ^ r[5]};
    const std::uint8_t* const tiles = memory.RamRange(r[4], kTiles);
    if ((width != 256u && width != 512u) || (height != 256u && height != 512u) || tiles == nullptr)
        return sheet->at = 0u, draw();
    const std::uint32_t map_bytes = width / 8u * (height / 8u) * 2u;
    const std::uint8_t* const map = memory.RamRange(r[5], map_bytes);
    if (map == nullptr) return sheet->at = 0u, draw();
    SumWords(tiles, kTiles, sum);
    SumWords(map, map_bytes, sum);
    for (std::uint32_t i = 0u; i < 16u; ++i) {
        const std::uint8_t* const row = memory.RamRange(T->sheet_palettes + i * 0x200u, 32u);
        if (row == nullptr) return sheet->at = 0u, draw();
        SumWords(row, 32u, sum);
    }
    const bool same = sum[0] == sheet->sum[0] && sum[1] == sheet->sum[1];
    sheet->sum[0] = sum[0];
    sheet->sum[1] = sum[1];
    // Drawn anew now and then all the same, should anything ever have gone wrong.
    if (!same || !lately || ++sheet->reused >= 32u) return sheet->reused = 0u, draw();
    // The graphics chip has the only copy, and a mark says so (GxPassRecorder::Copy).
    const std::uint32_t stride = width * 8u; // of four lines
    for (const std::uint32_t at : {r[3], r[3] + height / 8u * stride}) {
        std::uint32_t mark = 0u, word = 0u;
        if (!session.sheets_marked_) break;
        if (!memory.Load32(at, mark)) return draw();
        mark = __builtin_bswap32(mark);
        for (std::uint32_t i = 1u; i < 8u; ++i)
            if (!memory.Load32(at + i * 4u, word) || __builtin_bswap32(word) != mark + i)
                return sheet->reused = 0u, draw();
    }
    if (session.sheets_marked_) {
        const std::uint8_t* const outdated = memory.RamRange(r[3] + 32u, sizeof(gx::kGxSheetOutdated));
        if (outdated == nullptr || std::memcmp(outdated, gx::kGxSheetOutdated, sizeof(gx::kGxSheetOutdated)) == 0)
            return sheet->reused = 0u, draw();
    }
    ++session.sheet_stats_.kept;
    state.pc = state.lr & ~std::uint32_t{3u};
    return true;
}

// Version 5.0: both games redraw a sheet of 1024 or 2048 tiles for every picture,
// each a rectangle of its own with its own palette, through some 150
// instructions of the graphics library per tile. That was more than half of the
// game's time. The game itself draws the first tile, which sets everything up,
// and the last, which leaves the library as it would be. In between only the
// palette and the rectangle change, and those commands are made here.
bool NativeRuntimeSession::DispatchTileLoop(
    ppc::PPCState& state, void* context, std::string& error) {
    error.clear();
    auto& memory = static_cast<NativeRuntimeSession*>(context)->memory_;
    auto& r = state.gpr;
    const std::uint32_t blocks = r[24], block = r[16];
    // Position: 256x256 blocks, in each rows of 32 tiles.
    if (block >= blocks || blocks > 4u || r[26] > 1u || r[25] > 1u ||
        r[30] != r[18] + 256u || r[31] < r[17] || r[31] > r[17] + 256u)
        return false;
    const std::uint32_t top = r[31] - 256u;
    std::uint32_t at = block * 1024u + (r[17] - top) / 8u * 32u + (r[19] - r[18]) / 8u;
    const std::uint32_t last = blocks * 1024u - 1u;
    if (at == 0u || at >= last || ((r[17] - top) & 7u) != 0u || ((r[19] - r[18]) & 7u) != 0u ||
        r[19] >= r[30])
        return false;
    std::uint32_t gx = 0u, callback = 0u, names = 0u;
    if (!memory.Load32(r[2] - T->gx_data, gx) ||
        !memory.Load32(gx + kGxPaletteCallback, callback) ||
        callback != T->tile_palette_region || !memory.Load32(r[27] + 72u, names))
        return false;
    std::uint32_t palettes[16];
    for (std::uint32_t i = 0u; i < 16u; ++i)
        if (!memory.Load32(r[27] + (names + i) * 16u + 92u, palettes[i])) return false;

    std::uint32_t left = r[18], origin = top, tiles = r[15];
    GxCommands out;
    std::size_t count_at = 0u;
    std::uint32_t count = 0u, palette = 16u;
    const auto close = [&] {
        if (count == 0u) return;
        out.bytes[count_at] = static_cast<std::uint8_t>(count * 4u >> 8u);
        out.bytes[count_at + 1u] = static_cast<std::uint8_t>(count * 4u);
        count = 0u;
    };
    for (; at < last; ++at, tiles += 2u) {
        std::uint16_t tile = 0u;
        if (!memory.Load16(tiles, tile)) break; // the game goes on from this tile
        if (at % 1024u == 0u) {
            left = (at / 1024u & r[26]) << 8u;
            origin = (at / 1024u >> r[26] & r[25]) << 8u;
        }
        if (out.used + 48u > sizeof(out.bytes)) {
            close();
            (void)memory.WriteGp(out.bytes, out.used);
            out.used = 0u;
        }
        if ((tile & 15u) != palette || count == 0u) {
            close();
            if ((tile & 15u) != palette) {
                palette = tile & 15u;
                out.Bp(0x98u, palettes[palette]);
            }
            out.U8(0x80u); // rectangles, vertex format 0
            count_at = out.used;
            out.U16(0u);
        }
        ++count;
        const std::uint32_t x = left + (at & 31u) * 8u;
        const std::uint32_t y = origin + (at / 32u & 31u) * 8u;
        // The picture's place on the sheet, negative when mirrored.
        const auto place = [](std::uint32_t index, bool mirrored) {
            return mirrored ? 0u - index - 1u : index;
        };
        const std::uint32_t u = place(tile >> 6u & 31u, (tile & 0x20u) != 0u);
        const std::uint32_t v = place(tile >> 11u, (tile & 0x10u) != 0u);
        const std::uint32_t u0 = u << 7u, u1 = (u + 1u) << 7u;
        const std::uint32_t v0 = v << 7u, v1 = (v + 1u) << 7u;
        out.U16(x), out.U16(y + 8u), out.U16(u0), out.U16(v1);
        out.U16(x), out.U16(y), out.U16(u0), out.U16(v0);
        out.U16(x + 8u), out.U16(y), out.U16(u1), out.U16(v0);
        out.U16(x + 8u), out.U16(y + 8u), out.U16(u1), out.U16(v1);
    }
    close();
    if (out.used != 0u) (void)memory.WriteGp(out.bytes, out.used);
    // As the game's loops would have it at this tile.
    r[15] = tiles;
    r[16] = at / 1024u;
    r[18] = (r[16] & r[26]) << 8u;
    origin = (r[16] >> r[26] & r[25]) << 8u;
    r[30] = r[18] + 256u;
    r[31] = origin + 256u;
    r[17] = origin + (at / 32u & 31u) * 8u;
    r[29] = r[17] + 8u;
    r[19] = r[18] + (at & 31u) * 8u;
    return false; // the game's own code goes on, from here
}

// Alone, or while DrawLines runs, behind the lines before it.
bool NativeRuntimeSession::SendLine(const std::uint8_t* bytes, std::size_t count) noexcept {
    if (!lines_together_) return memory_.WriteGp(bytes, count);
    if (lines_used_ + count > line_bytes_.size()) return false;
    std::memcpy(line_bytes_.data() + lines_used_, bytes, count);
    lines_used_ += count;
    return true;
}

// Version 5.0: the routine at 0x800E6EAC (MM10 0x80021A34): one line of one
// background layer. False: nothing done, the game's own code is needed.
bool NativeRuntimeSession::DrawLayerLine(std::uint32_t objects, std::uint32_t shifts,
                                         std::uint32_t control, std::uint32_t registers,
                                         std::uint32_t line) noexcept {
    auto& memory = memory_;
    const std::uint32_t index = static_cast<std::uint32_t>(static_cast<std::int32_t>(control) >> 4);
    std::uint32_t gx = 0u, ready = 0u, dirty = 0u;
    std::uint16_t across = 0u, down = 0u, shape = 0u;
    std::uint8_t mode = 0u;
    if (!memory.Load32(state_.gpr[2] - T->gx_data, gx) || !memory.Load32(gx + kGxReady, ready) ||
        !memory.Load32(gx + kGxDirty, dirty) || ready == 0u || (dirty & ~1u) != 0u ||
        !memory.Load16(registers + index * 4u + 16u, across) ||
        !memory.Load16(registers + index * 4u + 18u, down) ||
        !memory.Load16(registers + index * 2u + 8u, shape) ||
        !memory.Read8(objects + shifts + 144u, mode))
        return false;
    if (mode >= 1u && mode <= 3u) { // moved line by line
        std::uint32_t table = 0u;
        if (!memory.Load32(objects + shifts * 4u + 148u, table)) return false;
        if (mode == 3u) {
            std::uint32_t both = 0u;
            if (!memory.Load32(table + line * 4u, both)) return false;
            across = static_cast<std::uint16_t>(both);
            down = static_cast<std::uint16_t>(both >> 16u);
        } else if (!memory.Load16(table + line * 2u, mode == 1u ? across : down)) {
            return false;
        }
    }
    const std::uint32_t object = objects + (control << 1u & 0x1E0u) + 16u;
    std::uint32_t o[8], region[2];
    for (std::uint32_t i = 0u; i < 8u; ++i)
        if (!memory.Load32(object + i * 4u, o[i])) return false;
    // A texture in plain colours without smaller copies.
    if ((o[7] & 3u) != 2u || o[5] != 5u) return false;
    const std::uint32_t regions = gx + kGxTextureRegions;
    if (!memory.Load32(regions, region[0]) || !memory.Load32(regions + 4u, region[1]))
        return false;

    GxCommands out;
    constexpr std::uint32_t kRegisters[6] = {0x80u, 0x84u, 0x88u, 0x8Cu, 0x90u, 0x94u};
    const std::uint32_t values[6] = {o[0], o[1], o[2], region[0], region[1], o[3]};
    for (std::uint32_t i = 0u; i < 6u; ++i) out.Bp(kRegisters[i], values[i]);
    // What the library remembers of it. The size of the texture is sent by its
    // next draw, because of the dirty mark: nothing here depends on that.
    const auto named = [&](std::uint32_t i) {
        return (values[i] & 0x00FFFFFFu) | kRegisters[i] << 24u;
    };
    (void)memory.Store32(object, named(0u));
    (void)memory.Store32(object + 4u, named(1u));
    (void)memory.Store32(object + 8u, named(2u));
    (void)memory.Store32(object + 12u, named(5u));
    (void)memory.Store32(regions, named(3u));
    (void)memory.Store32(regions + 4u, named(4u));
    (void)memory.Store32(gx + kGxTextureImage0, named(2u));
    (void)memory.Store32(gx + kGxTextureMode0, named(0u));
    (void)memory.Store32(gx + kGxDirty, dirty | 1u);
    (void)memory.Write16(gx + kGxBpSent, 0u);

    const std::uint32_t width = 256u << (shape >> 14u & 1u);
    const std::uint32_t height = 256u << (shape >> 15u & 1u);
    const auto shift = [](std::uint32_t size) { return 12u - (8u + (size >> 9u)); };
    const std::uint32_t u = across & (width - 1u);
    const std::uint32_t v = (down + line) & (height - 1u);
    out.U8(0xA8u); // a line
    out.U16(2u);
    out.U16(0u), out.U16(line + 9u), out.U16(u << shift(width)), out.U16(v << shift(height));
    out.U16(256u), out.U16(line + 9u);
    out.U16((u + 256u) << shift(width)), out.U16((v + 1u) << shift(height));
    return SendLine(out.bytes, out.used);
}

// V14: the routine at 0x800E7C10 (MM10 0x800227A0): one line of one sprite. Some 350 of
// them a picture went through the graphics library, up to 40% of the game's blocks.
// False: nothing done, the game's own code is needed.
bool NativeRuntimeSession::DrawSpriteLine(std::uint32_t sprite, std::uint32_t object,
                                          std::uint32_t line, std::uint32_t limit,
                                          std::uint32_t routines) noexcept {
    auto& memory = memory_;
    std::uint32_t shape = 0u, place = 0u, routine = 0u, word = 0u;
    if (!memory.Load32(sprite, shape) || !memory.Load32(sprite + 4u, place) ||
        (limit != 0u && (place >> 9u & 1u) != 0u) || // the game counts these
        !memory.Load32(routines + (place >> 4u & 0x1Cu), routine))
        return false;
    // The plain routine, or the one that only jumps to it.
    if (routine != T->sprite_strip &&
        (!memory.Load32(routine, word) ||
         word != (0x48000000u | ((T->sprite_strip - routine) & 0x03FFFFFCu))))
        return false;
    std::uint32_t gx = 0u, ready = 0u, dirty = 0u, callback = 0u;
    if (!memory.Load32(state_.gpr[2] - T->gx_data, gx) || !memory.Load32(gx + kGxReady, ready) ||
        !memory.Load32(gx + kGxDirty, dirty) || ready == 0u || (dirty & ~1u) != 0u ||
        !memory.Load32(gx + kGxPaletteCallback, callback) || callback != T->tile_palette_region)
        return false;
    std::uint32_t o[8], region[2];
    for (std::uint32_t i = 0u; i < 8u; ++i)
        if (!memory.Load32(object + i * 4u, o[i])) return false;
    // A texture with a palette (4 or 8 bits), without smaller copies.
    if ((o[7] & 3u) != 0u || (o[5] != 8u && o[5] != 9u)) return false;
    const std::uint32_t regions = gx + kGxTextureRegions;
    // That callback: lis r4, slwi, addi r4, add, addi r3, 88: the palettes' table.
    std::uint32_t high = 0u, low = 0u, palette = 0u;
    if (!memory.Load32(regions, region[0]) || !memory.Load32(regions + 4u, region[1]) ||
        !memory.Load32(callback, high) || !memory.Load32(callback + 8u, low) ||
        high >> 16u != 0x3C80u || low >> 16u != 0x3884u)
        return false;
    const std::uint32_t table = (high << 16u) +
        static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int16_t>(low)));
    const std::uint32_t palette_at = table + o[6] * 16u + 92u;
    if (!memory.Load32(palette_at, palette)) return false;

    GxCommands out;
    constexpr std::uint32_t kRegisters[7] = {0x80u, 0x84u, 0x88u, 0x8Cu, 0x90u, 0x94u, 0x98u};
    const std::uint32_t values[7] = {o[0], o[1], o[2], region[0], region[1], o[3], palette};
    const std::uint32_t homes[7] = {object, object + 4u, object + 8u, regions, regions + 4u,
                                    object + 12u, palette_at};
    // What the library remembers of it, as in DrawLayerLine.
    const auto named = [&](std::uint32_t i) {
        return (values[i] & 0x00FFFFFFu) | kRegisters[i] << 24u;
    };
    for (std::uint32_t i = 0u; i < 7u; ++i) {
        out.Bp(kRegisters[i], values[i]);
        (void)memory.Store32(homes[i], named(i));
    }
    (void)memory.Store32(gx + kGxTextureImage0, named(2u));
    (void)memory.Store32(gx + kGxTextureMode0, named(0u));
    (void)memory.Store32(gx + kGxDirty, dirty | 1u);
    (void)memory.Write16(gx + kGxBpSent, 0u);

    const std::uint32_t across = (shape >> 2u & 7u) + 3u, down = (shape >> 5u & 7u) + 3u;
    const std::uint32_t width = 1u << across;
    const std::uint32_t x = (place >> 12u & 0x3FFu) - ((place >> 21u & 1u) << 10u);
    const std::uint32_t y = (place >> 22u) - ((place >> 31u) << 10u) + line;
    // Mirrored: the repeated picture beside this one.
    const std::uint32_t u = (place >> 10u & 1u) << across;
    const std::uint32_t v = line + ((place >> 11u & 1u) << down);
    out.U8(0xA8u); // a line
    out.U16(2u);
    out.U16(x), out.U16(y + 9u), out.U16(u << (12u - across)), out.U16(v << (12u - down));
    out.U16(x + width), out.U16(y + 9u);
    out.U16((u + width) << (12u - across)), out.U16((v + 1u) << (12u - down));
    return SendLine(out.bytes, out.used);
}

// V19: every line from this one on, in the game's order: line by line, priority 3 down to
// 0, of each the layers and then the sprites. The game called four functions for each of
// some 900 steps a picture. What cannot be drawn here is left to the game's own code, at
// the start of its step; it comes back here after it. False: nothing done.
bool NativeRuntimeSession::DrawLines(ppc::PPCState& state) noexcept {
    auto& memory = memory_;
    struct Sprite { std::uint16_t index; std::int16_t first, end; };
    constexpr std::uint32_t kMost = 128u; // more than the picture has place for
    Sprite sprites[4][kMost];
    std::uint32_t counts[4]{}, controls[4]{}, layers[4]{}; // by priority: bits of layers
    std::uint32_t registers = 0u, list = 0u, end = 0u, limit = 0u;
    if (!memory.Load32(T->layer_state + 0x40u, registers) || !memory.Load32(T->sprite_state + 0x808u, end) ||
        !memory.Load32(T->sprite_state + 0x80Cu, list) || !memory.Load32(T->line_sprite_count + 4u, limit) ||
        (end > list && (end - list) / 8u > kMost))
        return false;
    for (std::uint32_t layer = 0u; layer < 4u; ++layer) {
        if (!memory.Load32(T->layer_control + layer * 4u, controls[layer])) return false;
        for (std::uint32_t p = 0u; p < 4u; ++p) {
            bool draws = false;
            if (!Mm9LayerDraws(memory, registers, controls[layer], p, draws)) return false;
            if (draws) layers[p] |= 1u << layer;
        }
    }
    for (std::uint32_t at = list, i = 0u; at < end; at += 8u, ++i) {
        Mm9SpriteLines lines{};
        if (!ReadMm9Sprite(memory, at, lines)) return false;
        sprites[lines.priority][counts[lines.priority]++] = {
            static_cast<std::uint16_t>(i), static_cast<std::int16_t>(lines.first),
            static_cast<std::int16_t>(lines.first + lines.height)};
    }
    const std::uint32_t routines = state.gpr[13] - T->sprite_routines;
    std::uint32_t priority = state.gpr[30];
    if (!memory.SendsGp()) return false;
    lines_together_ = true;
    lines_used_ = 0u;
    const auto send = [this] {
        if (lines_used_ != 0u) (void)memory_.WriteGp(line_bytes_.data(), lines_used_);
        lines_used_ = 0u;
    };
    for (std::uint32_t line = state.gpr[31]; line < kMm9DrawLines; ++line, priority = 3u) {
        if (line != state.gpr[31]) (void)memory.Store32(T->line_sprite_count, 0u);
        for (;; --priority) {
            bool drawn = true;
            const std::size_t before = lines_used_;
            for (std::uint32_t layer = 4u; drawn && layer-- != 0u;)
                if ((layers[priority] >> layer & 1u) != 0u)
                    drawn = DrawLayerLine(T->layer_objects, layer, controls[layer], registers, line);
            const std::int32_t here = static_cast<std::int32_t>(line);
            for (std::uint32_t i = 0u; drawn && i < counts[priority]; ++i) {
                const Sprite& sprite = sprites[priority][i];
                if (here >= sprite.first && here < sprite.end)
                    drawn = DrawSpriteLine(list + sprite.index * 8u, T->line_sprite_count + 8u + sprite.index * 32u,
                                           static_cast<std::uint32_t>(here - sprite.first), limit, routines);
            }
            if (!drawn) {
                // The game draws all of this step, so nothing of it may be sent here.
                lines_used_ = before;
                send();
                lines_together_ = false;
                // Into the game's layer routine as 0x800E7340 does.
                state.gpr[31] = state.gpr[3] = line;
                state.gpr[30] = state.gpr[4] = priority;
                state.lr = T->draw_order_loop + 0xCu;
                state.pc = T->layer_routine;
                return true;
            }
            if (lines_used_ >= 1024u) send();
            if (priority == 0u) break;
        }
    }
    send();
    lines_together_ = false;
    state.gpr[31] = kMm9DrawLines;
    state.gpr[30] = 0xFFFFFFFFu;
    state.pc = T->draw_order_done;
    return true;
}

// V19: the loop after that of the rows, 0x800E81E8 (MM10 0x80022D78): sends each row to
// the graphics processor's palette memory, through three functions of the library.
bool NativeRuntimeSession::LoadPaletteRows(const ppc::PPCState& state) noexcept {
    auto& memory = memory_;
    std::uint32_t gx = 0u, callback = 0u, high = 0u, low = 0u, flush = 0u;
    if (!memory.Load32(state.gpr[2] - T->gx_data, gx) || !memory.Load32(gx + kGxPaletteCallback, callback) ||
        callback != T->tile_palette_region || !memory.Load32(gx + 372u, flush) ||
        !memory.Load32(callback, high) || !memory.Load32(callback + 8u, low) ||
        high >> 16u != 0x3C80u || low >> 16u != 0x3884u)
        return false;
    const std::uint32_t table = (high << 16u) +
        static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int16_t>(low)));
    const std::uint32_t rows = state.gpr[30], entries = state.gpr[29] & 0xFFFFu;
    if (rows == 0u || rows > 0x100u) return false;
    GxCommands out;
    for (std::uint32_t row = 0u; row < rows; ++row) {
        const std::uint32_t region = table + (state.gpr[31] + row) * 16u + 88u;
        const std::uint32_t from = 0x64000000u | ((state.gpr[8] + row * 0x200u) >> 5u & 0x00FFFFFFu);
        std::uint32_t place = 0u;
        if (!memory.Load32(region, place)) return false; // the game does all of them again
        out.Bp(flush >> 24u, flush);
        out.Bp(0x64u, from);
        out.Bp(place >> 24u, place);
        out.Bp(flush >> 24u, flush);
        (void)memory.Store32(region + 4u, 0x800u | (place & 0x3FFu)); // RGB5A3
        (void)memory.Store32(region + 8u, from);
        (void)memory.Write32(region + 12u, entries << 16u);
        if (out.used + 20u > sizeof(out.bytes) || row + 1u == rows) {
            if (!memory.WriteGp(out.bytes, out.used)) return false;
            out.used = 0u;
        }
    }
    (void)memory.Write16(gx + kGxBpSent, 0u);
    return true;
}

bool NativeRuntimeSession::DispatchMm9LayerLoop(
    ppc::PPCState& state, void* context, std::string& error) {
    if (context == nullptr) {
        error = "MM9 layer-loop hook has no runtime session";
        return false;
    }
    auto& memory = static_cast<NativeRuntimeSession*>(context)->memory_;
    std::uint32_t registers = 0u, control = 0u;
    bool ok = static_cast<std::int32_t>(state.gpr[25]) < 4 &&
              memory.Read32(state.gpr[31] + 0x40u, registers);
    state.pc = T->layer_done; // every layer done
    while (ok) {
        bool draws = false;
        ok = memory.Read32(state.gpr[30], control) &&
             Mm9LayerDraws(memory, registers, control, state.gpr[24], draws);
        if (draws && !static_cast<NativeRuntimeSession*>(context)->DrawLayerLine(
                         state.gpr[29] - state.gpr[25], state.gpr[25], control, registers,
                         state.gpr[23])) {
            state.gpr[3] = control;
            state.gpr[7] = registers;
            state.pc = T->layer_draw; // the guest repeats the test and draws
            break;
        }
        state.gpr[25] -= 1u;
        state.gpr[29] -= 1u;
        state.gpr[28] -= 4u;
        state.gpr[30] -= 4u;
        if (static_cast<std::int32_t>(state.gpr[25]) < 0) break;
    }
    if (!ok) {
        error = "MM9 layer-loop hook could not read the layer state";
        return false;
    }
    error.clear();
    return true;
}

bool NativeRuntimeSession::DispatchMm9SpriteLoop(
    ppc::PPCState& state, void* context, std::string& error) {
    if (context == nullptr) {
        error = "MM9 sprite-loop hook has no runtime session";
        return false;
    }
    auto& memory = static_cast<NativeRuntimeSession*>(context)->memory_;
    const std::int32_t line = static_cast<std::int32_t>(state.gpr[24]);
    std::uint32_t end = 0u;
    bool ok = memory.Load32(state.gpr[30] + 0x808u, end) &&
              (state.gpr[27] >= end ||
               (end - state.gpr[27]) / 8u <= kMm9MaxSprites);
    state.pc = T->sprite_done; // end of the list
    for (; ok && state.gpr[27] < end;
         state.gpr[27] += 8u, state.gpr[28] += 0x20u) {
        Mm9SpriteLines lines{};
        ok = ReadMm9Sprite(memory, state.gpr[27], lines);
        if (lines.priority == state.gpr[25] && line >= lines.first &&
            line - lines.first < lines.height) {
            if (static_cast<NativeRuntimeSession*>(context)->DrawSpriteLine(
                    state.gpr[27], state.gpr[28],
                    static_cast<std::uint32_t>(line - lines.first), state.gpr[26],
                    state.gpr[23]))
                continue;
            state.pc = T->sprite_draw; // the guest repeats the test and draws
            break;
        }
    }
    if (!ok) {
        error = "MM9 sprite-loop hook could not read the sprite list";
        return false;
    }
    error.clear();
    return true;
}

bool NativeRuntimeSession::DispatchMm9SaveGprs(
    ppc::PPCState& state, void* context, std::string& error) {
    auto* session = static_cast<NativeRuntimeSession*>(context);
    for (std::uint32_t r = 14u + (state.pc - T->save_gpr14) / 4u; r < 32u; ++r)
        if (session == nullptr ||
            !session->memory_.Store32(state.gpr[11] - 4u * (32u - r), state.gpr[r])) {
            error = "MM9 register-save hook has an invalid stack";
            return false;
        }
    state.pc = state.lr & ~std::uint32_t{3u};
    error.clear();
    return true;
}

bool NativeRuntimeSession::DispatchMm9RestoreGprs(
    ppc::PPCState& state, void* context, std::string& error) {
    auto* session = static_cast<NativeRuntimeSession*>(context);
    for (std::uint32_t r = 14u + (state.pc - T->restore_gpr14) / 4u; r < 32u; ++r)
        if (session == nullptr ||
            !session->memory_.Load32(state.gpr[11] - 4u * (32u - r), state.gpr[r])) {
            error = "MM9 register-restore hook has an invalid stack";
            return false;
        }
    state.pc = state.lr & ~std::uint32_t{3u};
    error.clear();
    return true;
}

bool NativeRuntimeSession::DispatchMm9ByteFillLoop(
    ppc::PPCState& state, void* context, std::string& error) {
    auto* session = static_cast<NativeRuntimeSession*>(context);
    const std::uint32_t pattern = (state.gpr[3] & 0xFFu) * 0x01010101u;
    bool ok = session != nullptr && state.ctr != 0u && state.ctr <= 0x00800000u &&
              state.gpr[7] == state.gpr[4] + state.gpr[8];
    for (; ok && state.ctr != 0u; --state.ctr) {
        ok = session->memory_.Write32(state.gpr[7], pattern) &&
             session->memory_.Write32(state.gpr[7] + 4u, pattern);
        state.gpr[6] = state.gpr[7];
        state.gpr[7] += 8u;
        state.gpr[8] += 8u;
    }
    if (!ok) {
        error = "MM9 byte-fill hook has an invalid range";
        return false;
    }
    state.pc = T->byte_fill_loop + 0x30u;
    error.clear();
    return true;
}

// V19: memmove's other loops: 32 bytes a turn up or down, and the last bytes upwards.
// The way was chosen so that overlapping ranges come out right, as here. The last turn
// is always left to the game's own code, which so ends with the registers it should.
bool NativeRuntimeSession::DispatchMoveLoop(
    ppc::PPCState& state, void* context, std::string& error) {
    error.clear();
    auto& memory = static_cast<NativeRuntimeSession*>(context)->memory_;
    const bool down = state.pc == T->copy_lines_down;
    const std::uint32_t unit = state.pc == T->copy_bytes_up ? 1u : 32u;
    const std::uint32_t skip = unit == 1u ? 1u : 0u; // lbzu: the pointers are one behind
    std::uint32_t& from = state.gpr[4];
    std::uint32_t& to = state.gpr[down ? 12 : 8];
    while (state.ctr > 1u) {
        const std::uint32_t source = from + skip, target = to + skip;
        // To the nearer page edge; downwards the pointers are just above the data.
        const auto room = [down](std::uint32_t at) {
            return down ? ((at - 1u) & 4095u) + 1u : 4096u - (at & 4095u);
        };
        const std::uint32_t turns = std::min(state.ctr - 1u, std::min(room(source), room(target)) / unit);
        if (turns == 0u) break; // this one lies across the edge
        const std::uint32_t bytes = turns * unit, back = down ? bytes : 0u;
        const std::uint8_t* const in = static_cast<const GuestMemory&>(memory).RamRange(source - back, bytes);
        std::uint8_t* const out = memory.RamRange(target - back, bytes);
        if (in == nullptr || out == nullptr) break;
        std::memmove(out, in, bytes);
        from += down ? 0u - bytes : bytes;
        to += down ? 0u - bytes : bytes;
        state.ctr -= turns;
    }
    return false;
}

// memcpy/memmove's plain loops: lbzu r9,1(r7); stbu r9,1(r8); bdnz, or the same
// downwards with r4 and r12. Anything but ordinary RAM is left to the guest.
bool NativeRuntimeSession::DispatchByteCopyLoop(
    ppc::PPCState& state, void* context, std::string& error) {
    error.clear();
    auto& memory = static_cast<NativeRuntimeSession*>(context)->memory_;
    const bool up = state.pc == T->copy_forward_loop;
    std::uint32_t& from = state.gpr[up ? 7 : 4];
    std::uint32_t& to = state.gpr[up ? 8 : 12];
    if (state.ctr == 0u) return false;
    while (state.ctr != 0u) {
        // Up to the nearer page edge.
        const std::uint32_t source = up ? from + 1u : from - 1u;
        const std::uint32_t target = up ? to + 1u : to - 1u;
        const auto room = [up](std::uint32_t at) {
            return up ? 4096u - (at & 4095u) : (at & 4095u) + 1u;
        };
        const std::uint32_t count = std::min({state.ctr, room(source), room(target)});
        const std::uint32_t source_low = up ? source : source - (count - 1u);
        const std::uint32_t target_low = up ? target : target - (count - 1u);
        const std::uint8_t* const in =
            static_cast<const GuestMemory&>(memory).RamRange(source_low, count);
        std::uint8_t* const out = memory.RamRange(target_low, count);
        if (in == nullptr || out == nullptr) return false; // resumes at this byte
        if (out + count <= in || in + count <= out) {
            std::memcpy(out, in, count);
        } else { // overlapping: keep the guest's order
            for (std::uint32_t i = 0u; i < count; ++i) {
                const std::uint32_t k = up ? i : count - 1u - i;
                out[k] = in[k];
            }
        }
        state.gpr[9] = out[up ? count - 1u : 0u];
        from += up ? count : 0u - count;
        to += up ? count : 0u - count;
        state.ctr -= count;
    }
    state.pc += 12u; // blr
    return true;
}

// Version 12. The sound library of both games updates every playing voice 333
// times a second. One of its functions copies six numbers into a voice and then
// marks its volume, pitch, mix and filter as changed without looking whether
// they are. A Wii has the time for that; here it was a seventh of all the work.
// The mark is now left out when it cannot make a difference.
bool NativeRuntimeSession::DispatchVoiceOutParam(
    ppc::PPCState& state, void* context, std::string& error) {
    error.clear();
    auto& session = *static_cast<NativeRuntimeSession*>(context);
    auto& memory = session.memory_;
    const SoundAddresses& sound = *session.sound_;
    const std::uint32_t voice = state.gpr[3], output = state.gpr[4];
    if (output > 4u) return false;
    const std::uint8_t* from = memory.DirectLoad(state.gpr[5], 24u);
    const std::uint8_t* seen = memory.DirectLoad(voice, 256u);
    const std::uint8_t* master = memory.DirectLoad(sound.master, 44u);
    if (from == nullptr || seen == nullptr || master == nullptr) return false;
    // What else decides about the result without marking the voice itself: the
    // master volume and its fade, the output mode, and whether the voice has
    // just been started, stopped or given other channels.
    std::uint32_t signature = 0x811C9DC5u;
    const auto mix = [&signature](const std::uint8_t* bytes, unsigned words) {
        for (unsigned i = 0u; i < words; ++i) {
            std::uint32_t word;
            std::memcpy(&word, bytes + i * 4u, 4u);
            signature = (signature ^ word) * 16777619u;
        }
    };
    mix(master, 1u);
    mix(master + 28u, 4u);
    mix(seen + 12u, 8u);
    mix(seen + 156u, 1u);
    VoiceSeen& last = session.voices_seen_[(voice >> 5u) % session.voices_seen_.size()];
    // Refreshed ten times a second whatever happens.
    const bool same = last.voice == voice && last.signature == signature && last.age != 0u &&
                      std::memcmp(from, seen + 44u + output * 24u, 24u) == 0;
    if (same) {
        if (output == 0u) --last.age;
    } else {
        std::uint8_t* to = memory.DirectStore(voice + 44u + output * 24u, 24u);
        std::uint8_t* marks = memory.DirectStore(voice + sound.change_marks, 2u);
        if (to == nullptr || marks == nullptr) return false;
        last = {voice, signature, 32u};
        std::memcpy(to, from, 24u);
        marks[sound.marks_are_16_bit ? 1u : 0u] |= 0x3Cu;
    }
    state.pc = state.lr & ~std::uint32_t{3u};
    return true;
}

// Goes to the next used slot at once.
bool NativeRuntimeSession::DispatchTrackSlots(
    ppc::PPCState& state, void* context, std::string& error) {
    error.clear();
    auto& session = *static_cast<NativeRuntimeSession*>(context);
    for (const SoundAddresses::SlotLoop& loop : session.sound_->loops) {
        if (state.pc != loop.entry) continue;
        std::uint32_t index = state.gpr[loop.index], slot = state.gpr[loop.slot], value = 0u;
        for (; index < 16u; ++index, slot += 4u) {
            if (!session.memory_.Load32(slot + 284u, value)) return false;
            if (value != 0u) break;
        }
        state.gpr[loop.index] = index;
        state.gpr[loop.slot] = slot;
        if (value != 0u) state.gpr[loop.value] = value;
        state.pc = value != 0u ? loop.found : loop.end;
        return true;
    }
    return false;
}

// Skips the empty lists, and clears the marks of all unused voices, up to the
// first one that has work for the game's own code.
bool NativeRuntimeSession::DispatchVoiceSweep(
    ppc::PPCState& state, void* context, std::string& error) {
    error.clear();
    auto& session = *static_cast<NativeRuntimeSession*>(context);
    auto& memory = session.memory_;
    const SoundAddresses::VoiceSweep& sweep = session.sound_->sweep;
    if (state.pc == sweep.lists) {
        std::uint32_t list = state.gpr[27], head = 0u;
        if (list == 0u || list > 31u) return false;
        for (; list != 0u; --list) {
            if (!memory.Load32(sweep.heads + list * 4u, head)) return false;
            if (head != 0u) break;
        }
        state.gpr[27] = list;
        state.gpr[3] = head;
        state.pc = list != 0u ? sweep.list_found : sweep.lists_end;
        return true;
    }
    std::uint32_t blocks = 0u, voice = state.gpr[25];
    if (!memory.Load32(sweep.blocks, blocks)) return false;
    state.pc = sweep.sweep_end;
    for (unsigned count = 0u; voice != 0u; ++count) {
        std::uint32_t waiting = 0u, index = 0u, next = 0u;
        // Anything odd is left to the game's own loop, which starts here again.
        if (count == 96u || !memory.Load32(voice + 32u, waiting) ||
            !memory.Load32(voice + 24u, index) || !memory.Load32(voice, next)) {
            state.gpr[25] = voice;
            state.pc = sweep.sweep;
            return false;
        }
        if (waiting != 0u) {
            state.pc = sweep.sweep_found;
            break;
        }
        if (!memory.Store32(voice + 32u, 0u) ||
            !memory.Write16(blocks + index * 320u + 16u, 0u)) {
            state.gpr[25] = voice;
            state.pc = sweep.sweep;
            return false;
        }
        voice = next;
    }
    state.gpr[25] = voice;
    return true;
}

// The game's loops over (voice, output) setters: each value is limited to 0..1
// and the voice is marked only when it differs from the last one.
bool NativeRuntimeSession::DispatchVoicePush(
    ppc::PPCState& state, void* context, std::string& error) {
    error.clear();
    auto& session = *static_cast<NativeRuntimeSession*>(context);
    auto& memory = session.memory_;
    std::uint32_t voice = 0u;
    if (!memory.Load32(state.gpr[30] + 236u, voice)) return false;
    const std::uint8_t* from = memory.DirectLoad(state.gpr[1] + 24u, 44u);
    std::uint8_t* to = memory.DirectStore(voice + 160u, 96u);
    if (from == nullptr || to == nullptr) return false;
    bool changed = false;
    const auto put = [&](unsigned source, unsigned target, bool add_one) {
        std::uint32_t raw, old_raw;
        std::memcpy(&raw, from + source - 24u, 4u);
        std::memcpy(&old_raw, to + target - 160u, 4u);
        raw = __builtin_bswap32(raw);
        old_raw = __builtin_bswap32(old_raw);
        float value, old;
        std::memcpy(&value, &raw, 4u);
        std::memcpy(&old, &old_raw, 4u);
        if (add_one) value += 1.0f;
        if (value > 1.0f) value = 1.0f;
        else if (value < 0.0f) value = 0.0f;
        if (value == old) return;
        std::memcpy(&raw, &value, 4u);
        raw = __builtin_bswap32(raw);
        std::memcpy(to + target - 160u, &raw, 4u);
        changed = true;
    };
    for (unsigned i = 0u; i < 3u; ++i) put(56u + i * 4u, 192u + i * 4u, false);
    for (unsigned i = 0u; i < 4u; ++i) {
        put(40u + i * 4u, 204u + i * 4u, false);
        put(24u + i * 4u, 220u + i * 4u, true);
        put(24u + i * 4u, 236u + i * 4u, false);
    }
    if (changed) to[session.sound_->change_marks - 160u] |= 0x10u;
    state.pc = session.sound_->push_end;
    return true;
}

// OSMutex: +0 waiting threads, +8 owner, +12 count, +16 next, +20 previous.
// OSThread: +720 priority, +724 base priority, +756/+760 held mutexes.
bool NativeRuntimeSession::DispatchLockMutex(
    ppc::PPCState& state, void* context, std::string& error) {
    error.clear();
    auto& memory = static_cast<NativeRuntimeSession*>(context)->memory_;
    const std::uint32_t mutex = state.gpr[3];
    const auto mapped = [&memory](std::uint32_t address, std::uint32_t bytes) {
        return memory.DirectLoad(address, bytes) != nullptr ||
               memory.IsMappedRange(address, bytes);
    };
    std::uint32_t thread = 0u, owner = 0u, count = 0u, tail = 0u;
    if (!memory.Load32(0x800000E4u, thread) || thread == 0u ||
        !memory.Load32(mutex + 8u, owner) || !memory.Load32(mutex + 12u, count) ||
        !memory.Load32(thread + 760u, tail) || !mapped(mutex, 24u) ||
        (tail != 0u && !mapped(tail + 16u, 4u)))
        return false;
    if (owner == 0u) {
        (void)memory.Store32(mutex + 8u, thread);
        (void)memory.Store32(tail == 0u ? thread + 756u : tail + 16u, mutex);
        (void)memory.Store32(mutex + 20u, tail);
        (void)memory.Store32(mutex + 16u, 0u);
        (void)memory.Store32(thread + 760u, mutex);
    } else if (owner != thread) {
        return false; // the guest waits for it
    }
    (void)memory.Store32(mutex + 12u, count + 1u);
    state.pc = state.lr & ~std::uint32_t{3u};
    return true;
}

bool NativeRuntimeSession::DispatchUnlockMutex(
    ppc::PPCState& state, void* context, std::string& error) {
    error.clear();
    auto& memory = static_cast<NativeRuntimeSession*>(context)->memory_;
    const std::uint32_t mutex = state.gpr[3];
    const auto mapped = [&memory](std::uint32_t address, std::uint32_t bytes) {
        return memory.DirectLoad(address, bytes) != nullptr ||
               memory.IsMappedRange(address, bytes);
    };
    std::uint32_t thread = 0u, owner = 0u, count = 0u;
    if (!memory.Load32(0x800000E4u, thread) || thread == 0u ||
        !memory.Load32(mutex + 8u, owner) || !memory.Load32(mutex + 12u, count) ||
        !mapped(mutex, 24u))
        return false;
    if (owner == thread && count != 1u) {
        (void)memory.Store32(mutex + 12u, count - 1u);
    } else if (owner == thread) {
        std::uint32_t waiting = 0u, next = 0u, previous = 0u, priority = 0u, base = 0u,
                      hint = 0u;
        if (!memory.Load32(mutex, waiting) || !memory.Load32(mutex + 16u, next) ||
            !memory.Load32(mutex + 20u, previous) ||
            !memory.Load32(thread + 720u, priority) ||
            !memory.Load32(thread + 724u, base) ||
            !memory.Load32(state.gpr[13] - T->reschedule_hint, hint) ||
            !mapped(thread + 756u, 8u) ||
            (next != 0u && !mapped(next + 20u, 4u)) ||
            (previous != 0u && !mapped(previous + 16u, 4u)))
            return false;
        // Waking a thread, restoring a raised priority or switching threads is
        // the guest scheduler's work.
        if (waiting != 0u || hint != 0u ||
            static_cast<std::int32_t>(priority) < static_cast<std::int32_t>(base))
            return false;
        (void)memory.Store32(mutex + 12u, 0u);
        (void)memory.Store32(next == 0u ? thread + 760u : next + 20u, previous);
        (void)memory.Store32(previous == 0u ? thread + 756u : previous + 16u, next);
        (void)memory.Store32(mutex + 8u, 0u);
    }
    state.pc = state.lr & ~std::uint32_t{3u};
    return true;
}

// Two big-endian RGB5A3 entries, as they lie in memory: (color >> 1) | 0x8000.
static inline std::uint32_t OpaquePair(std::uint32_t raw) noexcept
{
    return ((raw >> 1u) & 0x7F7F7F7Fu) | ((raw & 0x00010001u) << 15u) | 0x00800080u;
}

bool NativeRuntimeSession::DispatchMm9PaletteLoop(
    ppc::PPCState& state, void* context, std::string& error) {
    if (context == nullptr) {
        error = "MM9 palette hook has no runtime session";
        return false;
    }
    auto& memory = static_cast<NativeRuntimeSession*>(context)->memory_;
    const std::uint32_t colors = state.gpr[29];
    bool ok = colors <= 0x100u && state.gpr[30] <= 0x100u;
    for (; ok && state.gpr[28] < state.gpr[30];
         ++state.gpr[28], state.gpr[5] += 0x200u) {
        // Entry 0 is transparent; the rest become opaque RGB5A3.
        const std::uint32_t row = state.gpr[8] + state.gpr[5];
        std::uint32_t source = state.gpr[10] + 2u;
        // Version 3.0: most entries already hold their colour, and the picture
        // being drawn may still use them. Only store what changes.
        const GuestMemory& view = memory;
        const std::uint8_t* from = colors > 1u
            ? view.RamRange(source, (colors - 1u) * 2u) : nullptr;
        // A bank the game never filled has no page of its own: read its zeros.
        alignas(4) std::uint8_t copy[0x202];
        if (from == nullptr && colors > 1u && source < 0xFFFFFC00u &&
            view.ReadRamBytes(source, copy + 2, (colors - 1u) * 2u))
            from = copy + 2;
        const std::uint8_t* old = view.RamRange(row, colors * 2u);
        if (from != nullptr && old != nullptr) {
            ok = memory.Write16(row, static_cast<std::uint16_t>(state.gpr[9]));
            for (std::uint32_t i = 1u; ok && i < colors; ++i, from += 2) {
                // Eight at a time while nothing changes: the game converts
                // every palette of a bank again for each one it uses.
                while (colors - i >= 8u &&
                       ((reinterpret_cast<std::uintptr_t>(from) |
                         reinterpret_cast<std::uintptr_t>(old + i * 2u)) & 3u) == 0u) {
                    using Word = std::uint32_t __attribute__((may_alias));
                    const Word* in = reinterpret_cast<const Word*>(from);
                    const Word* is = reinterpret_cast<const Word*>(old + i * 2u);
                    std::uint32_t change = 0u;
                    for (unsigned n = 0u; n < 4u; ++n)
                        change |= OpaquePair(in[n]) ^ is[n];
                    if (change != 0u) break;
                    i += 8u;
                    from += 16;
                }
                if (i >= colors) break;
                const auto high = static_cast<std::uint8_t>((from[0] >> 1u) | 0x80u);
                const auto low = static_cast<std::uint8_t>((from[0] << 7u) | (from[1] >> 1u));
                if (old[i * 2u] == high && old[i * 2u + 1u] == low) continue;
                ok = memory.Write16(row + i * 2u,
                                    static_cast<std::uint16_t>(high << 8u | low));
            }
            state.gpr[10] = source + (colors - 1u) * 2u;
            continue;
        }
        ok = memory.Write16(row, static_cast<std::uint16_t>(state.gpr[9]));
        for (std::uint32_t i = 1u; ok && i < colors; ++i, source += 2u) {
            const std::uint8_t* from = memory.DirectLoad(source, 2u);
            std::uint8_t* to = memory.DirectStore(row + i * 2u, 2u);
            if (from != nullptr && to != nullptr) {
                // (color >> 1) | 0x8000, a byte at a time.
                const std::uint8_t high = from[0];
                to[1] = static_cast<std::uint8_t>((high << 7u) | (from[1] >> 1u));
                to[0] = static_cast<std::uint8_t>((high >> 1u) | 0x80u);
                continue;
            }
            memory.RememberLoad(source);
            memory.RememberStore(row + i * 2u);
            std::uint16_t color = 0u;
            ok = memory.Read16(source, color) &&
                 memory.Write16(row + i * 2u,
                                static_cast<std::uint16_t>((color >> 1u) | 0x8000u));
        }
        state.gpr[10] = source;
    }
    if (!ok) {
        error = "MM9 palette hook has an invalid palette bank";
        return false;
    }
    state.pc = T->palette_loop + (static_cast<NativeRuntimeSession*>(context)->LoadPaletteRows(state) ? 0x64u : 8u);
    error.clear();
    return true;
}

bool NativeRuntimeSession::DispatchMm9HuffmanLoop(
    ppc::PPCState& state, void* context, std::string& error) {
    if (context == nullptr) {
        error = "MM9 Huffman hook has no runtime session";
        return false;
    }
    GuestMemory& memory = static_cast<NativeRuntimeSession*>(context)->memory_;
    // r29 = CXUncompContextHuffman, r31/r30 = input pointer and bytes left.
    const std::uint32_t c = state.gpr[29];
    std::uint32_t input = state.gpr[31];
    std::uint32_t input_left = state.gpr[30];
    std::uint32_t output = 0u, output_left = 0u, node = 0u, bits = 0u, word = 0u;
    std::uint8_t bit_count = 0u, word_bits = 0u, symbol_bits = 0u;
    bool ok = memory.Read32(c, output) && memory.Read32(c + 4u, output_left) &&
              memory.Read32(c + 0x0Cu, node) && memory.Read32(c + 0x10u, bits) &&
              memory.Read32(c + 0x14u, word) && memory.Read8(c + 0x1Au, bit_count) &&
              memory.Read8(c + 0x1Bu, word_bits) &&
              memory.Read8(c + 0x1Cu, symbol_bits) &&
              symbol_bits != 0u && symbol_bits <= 8u;
    if (!ok) {
        error = "MM9 Huffman hook has an invalid decompression context";
        return false;
    }
    std::uint32_t exit = T->huffman_done;
    while (ok && static_cast<std::int32_t>(output_left) > 0) {
        while (ok && bit_count < 32u && input_left != 0u) {
            std::uint8_t value = 0u;
            ok = memory.Read8(input++, value);
            --input_left;
            bits |= static_cast<std::uint32_t>(value) << bit_count;
            bit_count = static_cast<std::uint8_t>(bit_count + 8u);
        }
        if (bit_count < 32u) {
            exit = T->huffman_need_input;
            state.gpr[3] = output_left;
            break;
        }
        while (ok && bit_count != 0u) {
            std::uint8_t entry = 0u;
            ok = memory.Read8(node, entry);
            const std::uint32_t bit = bits >> 31u;
            bits <<= 1u;
            --bit_count;
            node = (node & ~1u) + bit + ((entry & 0x3Fu) + 1u) * 2u;
            if (((static_cast<std::uint32_t>(entry) << bit) & 0x80u) == 0u)
                continue;
            std::uint8_t symbol = 0u;
            ok = memory.Read8(node, symbol) && ok;
            word = (word >> symbol_bits) |
                   (static_cast<std::uint32_t>(symbol) << (32u - symbol_bits));
            word_bits = static_cast<std::uint8_t>(word_bits + symbol_bits);
            node = c + 0x21u;
            if (static_cast<std::int32_t>(output_left) <=
                static_cast<std::int32_t>((word_bits >> 3u) & 0x1Fu)) {
                // Last partial word: right-align what has been decoded.
                word = word_bits == 0u || word_bits > 32u ? 0u
                                                          : word >> (32u - word_bits);
                word_bits = 32u;
            }
            if (word_bits != 32u)
                continue;
            // The stream stores little-endian words.
            ok = memory.Write32(output, (word << 24u) | ((word & 0xFF00u) << 8u) |
                                        ((word >> 8u) & 0xFF00u) | (word >> 24u)) && ok;
            output += 4u;
            output_left -= 4u;
            word_bits = 0u;
            if (static_cast<std::int32_t>(output_left) <= 0)
                break;
        }
    }
    ok = ok && memory.Write32(c, output) && memory.Write32(c + 4u, output_left) &&
         memory.Write32(c + 0x0Cu, node) && memory.Write32(c + 0x10u, bits) &&
         memory.Write32(c + 0x14u, word) && memory.Write8(c + 0x1Au, bit_count) &&
         memory.Write8(c + 0x1Bu, word_bits);
    if (!ok) {
        error = "MM9 Huffman decompression touched unmapped guest memory";
        return false;
    }
    state.gpr[31] = input;
    state.gpr[30] = input_left;
    state.pc = exit;
    error.clear();
    return true;
}

bool NativeRuntimeSession::DispatchMm9UncompressLz(
    ppc::PPCState& state, void* context, std::string& error) {
    if (context == nullptr) {
        error = "MM9 LZ decompression hook has no runtime session";
        return false;
    }
    GuestMemory& memory = static_cast<NativeRuntimeSession*>(context)->memory_;
    std::uint32_t source = state.gpr[3];
    std::uint32_t destination = state.gpr[4];
    bool ok = true;
    const auto next = [&]() -> std::uint32_t {
        std::uint8_t value = 0u;
        ok = memory.Read8(source++, value) && ok;
        return value;
    };
    // Header: type byte (low nibble selects extended lengths), then a 24-bit
    // little-endian size, or a 32-bit one in the next word when that is zero.
    const bool extended = (next() & 0x0Fu) != 0u;
    std::uint32_t remaining = next();
    remaining |= next() << 8u;
    remaining |= next() << 16u;
    if (remaining == 0u)
        for (unsigned shift = 0u; shift < 32u; shift += 8u)
            remaining |= next() << shift;
    while (ok && remaining != 0u) {
        std::uint32_t flags = next();
        for (unsigned i = 0u; ok && i < 8u && remaining != 0u; ++i, flags <<= 1u) {
            if ((flags & 0x80u) == 0u) {
                ok = memory.Write8(destination++,
                                   static_cast<std::uint8_t>(next())) && ok;
                --remaining;
                continue;
            }
            std::uint32_t first = next();
            std::uint32_t length = first >> 4u;
            if (!extended) {
                length += 3u;
            } else if (length == 1u) {
                const std::uint32_t middle = next();
                const std::uint32_t last = next();
                length = ((first & 0x0Fu) << 12u) + (middle << 4u) +
                         (last >> 4u) + 0x111u;
                first = last;
            } else if (length == 0u) {
                const std::uint32_t last = next();
                length = ((first & 0x0Fu) << 4u) + (last >> 4u) + 0x11u;
                first = last;
            } else {
                length += 1u;
            }
            const std::uint32_t distance = (((first & 0x0Fu) << 8u) | next()) + 1u;
            length = std::min(length, remaining);
            remaining -= length;
            // Byte order matters: runs overlap their own output.
            for (; ok && length != 0u; --length, ++destination) {
                std::uint8_t value = 0u;
                ok = memory.Read8(destination - distance, value) &&
                     memory.Write8(destination, value);
            }
        }
    }
    if (!ok) {
        error = "MM9 LZ decompression touched unmapped guest memory";
        return false;
    }
    // Volatile registers the leaf routine leaves behind that identify its end.
    state.gpr[4] = destination;
    state.gpr[8] = source;
    state.gpr[9] = 0u;
    state.pc = state.lr & ~std::uint32_t{3u};
    error.clear();
    return true;
}

bool NativeRuntimeSession::DispatchMm9DcZeroRange(
    ppc::PPCState& state, void* context, std::string& error) {
    if (context == nullptr) {
        error = "MM9 DCZeroRange hook has no runtime session";
        return false;
    }
    auto* session = static_cast<NativeRuntimeSession*>(context);
    const std::uint32_t address = state.gpr[3];
    const std::uint32_t length = state.gpr[4];
    // cmplwi r4,0: CR0 = GT or EQ, plus the current XER summary overflow bit.
    state.cr = (state.cr & 0x0FFFFFFFu) |
               (length != 0u ? 0x40000000u : 0x20000000u) |
               ((state.xer >> 3u) & 0x10000000u);
    if (length != 0u) {
        const std::uint32_t misalignment = address & 31u;
        const std::uint32_t count = (length + misalignment + 31u) >> 5u;
        if (count == 0u ||
            !session->memory_.ZeroCacheBlocks32(address, count)) {
            error = "MM9 DCZeroRange covers unmapped guest memory";
            return false;
        }
        state.gpr[3] = address + count * 32u;
        state.gpr[4] = count;
        state.gpr[5] = misalignment;
        state.ctr = 0u;
    }
    state.pc = state.lr & ~std::uint32_t{3u};
    error.clear();
    return true;
}

// DR-152: which DLC packs may be opened. The game asks the Wii Shop library,
// which needs Nintendo's servers. Here a pack is owned when the files of the
// user's own DLC title are present; the title's index was checked when it was
// mounted. The in-game shop also starts this library: it is told that there is
// no connection, as on a Wii that is offline.
bool NativeRuntimeSession::DispatchDlcInit(ppc::PPCState& state, void* context,
                                           std::string& error) {
    const auto* session = static_cast<const NativeRuntimeSession*>(context);
    const bool loader = state.lr >= T->dlc_loader_begin && state.lr < T->dlc_loader_end;
    state.gpr[3] = loader && session->dlc_store_ != nullptr &&
                   session->dlc_store_->mounted() ? 1u : 0u;
    state.pc = state.lr & ~std::uint32_t{3u};
    error.clear();
    return true;
}

bool NativeRuntimeSession::DispatchDlcList(ppc::PPCState& state, void* context,
                                           std::string& error) {
    return DispatchDlcInit(state, context, error);
}

bool NativeRuntimeSession::DispatchDlcCheck(ppc::PPCState& state, void* context,
                                            std::string& error) {
    const auto* session = static_cast<const NativeRuntimeSession*>(context);
    // r3 = content index; r4 = 1 "bought" or 2 "installed". The pack's own file
    // must be there with the size the title's index gives, so that a partial
    // set of packs works too.
    bool present = false;
    cnt::ContentStore* const store = session->dlc_store_;
    if (store != nullptr && store->mounted() && state.gpr[3] <= 0xFFFFu &&
        (state.gpr[3] >= 32u || (session->dlc_allowed_ >> state.gpr[3] & 1u) != 0u)) {
        const auto index = static_cast<std::uint16_t>(state.gpr[3]);
        const cnt::ContentRecord* const record = store->find_by_index(index);
        cnt::ContentStore::Handle handle = 0u;
        if (record != nullptr && record->type == 0x4001u &&
            store->open(index, true, &handle) == cnt::Result::Ok) {
            present = true;
            (void)store->close(handle);
        }
    }
    state.gpr[3] = present ? 1u : 0u;
    state.pc = state.lr & ~std::uint32_t{3u};
    error.clear();
    return true;
}

bool NativeRuntimeSession::DispatchDlcExit(ppc::PPCState& state, void*,
                                           std::string& error) {
    state.pc = state.lr & ~std::uint32_t{3u};
    error.clear();
    return true;
}

bool NativeRuntimeSession::DispatchMm9AveI2cWrite(
    ppc::PPCState& state, void* context, std::string& error) {
    if (context == nullptr) {
        error = "MM9 AVE I2C hook has no runtime session";
        return false;
    }
    auto* session = static_cast<NativeRuntimeSession*>(context);
    if (session->title_profile_ == NativeTitleProfile::Generic) {
        error = "MM9 AVE I2C bypass called outside the verified WR9E profile";
        return false;
    }
    if (state.gpr[3] != kMm9AveI2cAddress ||
        state.gpr[5] == 0u || state.gpr[5] > 64u ||
        !session->memory_.IsMappedRange(state.gpr[4], state.gpr[5])) {
        error = "MM9 AVE I2C write has an unexpected device address or payload";
        return false;
    }
    if (state.lr == 0u || (state.lr & 3u) != 0u ||
        !session->memory_.IsMappedRange(state.lr, 4u)) {
        error = "MM9 AVE I2C write has an invalid return address";
        return false;
    }
    // The observed callers use the 8-bit AVE address 0xE0 and only send
    // short register/value payloads. This 3DS has no Wii AVE chip; the 3DS
    // presenter owns video output, so acknowledge this hardware-only write.
    state.gpr[3] = 1u;
    state.pc = state.lr;
    error.clear();
    return true;
}

bool NativeRuntimeSession::ValidateMm9DvdNewContextEntry(
    const GuestMemory& memory, const ppc::PPCState& state,
    std::string& error) {
    // WR9E _SDA_BASE_ is 0x804F4660. newContext reads its DVD globals via
    // negative r13-relative offsets, so require the verified title base and
    // a mapped, aligned caller return address before servicing the request.
    if (state.gpr[13] != T->small_data_area) {
        error = "MM9 DVD newContext has an invalid r13 SDA base";
        return false;
    }
    if (state.lr == 0u || (state.lr & 3u) != 0u ||
        !memory.IsMappedRange(state.lr, 4u)) {
        error = "MM9 DVD newContext has an invalid caller return address";
        return false;
    }
    const std::uint32_t sda = state.gpr[13];
    const std::uint32_t required_offsets[] = {
        T->dvd_request_index,
        T->dvd_context_index,
        T->dvd_request_pool,
        T->dvd_active,
        T->di_fd
    };
    for (const std::uint32_t offset : required_offsets) {
        if (sda < offset || !memory.IsMappedRange(sda - offset, 4u)) {
            error = "MM9 DVD newContext SDA globals are outside mapped guest memory";
            return false;
        }
    }
    // The retail PPC routine stores incoming r3 verbatim in the DVD context;
    // it does not require a non-null or aligned pointer at this entry point.
    error.clear();
    return true;
}

bool NativeRuntimeSession::DispatchMm9DvdNewContext(
    ppc::PPCState& state, void* context, std::string& error) {
    if (context == nullptr) {
        error = "MM9 DVD newContext hook has no runtime session";
        return false;
    }
    auto* session = static_cast<NativeRuntimeSession*>(context);
    if (session->title_profile_ == NativeTitleProfile::Generic ||
        !ValidateMm9DvdNewContextEntry(session->memory_, state, error)) {
        if (error.empty())
            error = "MM9 DVD newContext called outside the verified WR9E profile";
        return false;
    }

    const std::uint32_t request_index_address =
        state.gpr[13] - T->dvd_request_index;
    const std::uint32_t context_index_address =
        state.gpr[13] - T->dvd_context_index;
    const std::uint32_t request_pool_address =
        state.gpr[13] - T->dvd_request_pool;
    const std::uint32_t active_flag_address =
        state.gpr[13] - T->dvd_active;
    const std::uint32_t di_fd_address = state.gpr[13] - T->di_fd;

    std::uint32_t request_index = 0u, context_index = 0u;
    std::uint32_t request_pool = 0u, raw_fd = 0u;
    if (!session->memory_.Read32(request_index_address, request_index) ||
        !session->memory_.Read32(context_index_address, context_index) ||
        !session->memory_.Read32(request_pool_address, request_pool) ||
        !session->memory_.Read32(di_fd_address, raw_fd) ||
        request_pool == 0u || (request_pool & 0x1Fu) != 0u ||
        request_index > 3u || context_index > 3u) {
        error = "MM9 DVD request pool, descriptor, or ring index is invalid";
        return false;
    }

    // newContext increments the request-buffer ring before writing opcode 0x86.
    request_index = (request_index + 1u) & 3u;
    if (!session->memory_.Write32(request_index_address, request_index)) {
        error = "cannot advance MM9 DVD request-buffer index";
        return false;
    }
    const std::uint64_t request_virtual_wide =
        static_cast<std::uint64_t>(request_pool) + request_index * 0x20u;
    if (request_virtual_wide > std::numeric_limits<std::uint32_t>::max()) {
        error = "MM9 DVD request-buffer address overflow";
        return false;
    }
    const std::uint32_t request_virtual =
        static_cast<std::uint32_t>(request_virtual_wide);
    const std::uint32_t request_physical = request_virtual & 0x1FFFFFFFu;
    if (!session->memory_.Write8(request_virtual, 0x86u)) {
        error = "cannot write MM9 DVD clear-cover request opcode";
        return false;
    }

    const std::uint32_t guest_context =
        T->dvd_context_pool + context_index * 0x20u;
    std::uint8_t in_use = 0u;
    std::uint32_t magic = 0u;
    if (!session->memory_.Read8(guest_context + 8u, in_use) ||
        !session->memory_.Read32(guest_context + 12u, magic)) {
        error = "MM9 DVD context pool is not mapped";
        return false;
    }
    std::fprintf(stderr,
                 "DR_DVDTRACE hook pc=%08X lr=%08X r13=%08X req=%u ctx=%u slot=%08X inuse=%u magic=%08X r3=%08X\n",
                 state.pc, state.lr, state.gpr[13], request_index,
                 context_index, guest_context, static_cast<unsigned>(in_use),
                 magic, state.gpr[3]);
    if (in_use != 0u || magic != kMm9DvdContextMagic) {
        // This mirrors the retail invariant without concealing corruption:
        // do not clear a context owned by another in-flight transaction.
        state.gpr[3] = 0u;
        state.pc = state.lr;
        error.clear();
        return true;
    }

    if (!session->memory_.Write32(guest_context, state.gpr[3]) ||
        !session->memory_.Write32(guest_context + 4u, 1u) ||
        !session->memory_.Write8(guest_context + 8u, 1u) ||
        !session->memory_.Write32(context_index_address,
                                  (context_index + 1u) & 3u) ||
        !session->memory_.Write8(active_flag_address, 1u)) {
        error = "cannot reserve MM9 DVD async context";
        return false;
    }

    std::int32_t ios_result = ios::kIosENoEnt;
    (void)session->ios_server_.InvokeMm9DiClearCoverInterrupt(
        session->memory_, static_cast<std::int32_t>(raw_fd),
        request_physical, ios_result);

    try {
        session->deferred_guest_callbacks_.push_back(DeferredGuestCallback{
            T->dvd_ioctl_callback,
            static_cast<std::uint32_t>(ios_result), guest_context, 0u});
        std::fprintf(stderr,
                     "DR_DVDTRACE queued callback entry=%08X result=%d arg=%08X return_pc=%08X queue=%zu\n",
                     T->dvd_ioctl_callback, ios_result, guest_context,
                     state.lr, session->deferred_guest_callbacks_.size());
    } catch (...) {
        // This context was reserved by this invocation, so rollback is safe.
        (void)session->memory_.Write8(guest_context + 8u, 0u);
        (void)session->memory_.Write32(guest_context, 0u);
        error = "cannot queue MM9 DVD completion callback";
        return false;
    }

    // IOS_IoctlAsync accepted the request. Completion is delivered by running
    // the game's own callback (0x80102914), which validates the context magic,
    // calls its owner callback, and releases inUse. This is intentionally not
    // a host-side force-clear of the retail context state.
    state.gpr[3] = 1u;
    state.pc = state.lr;
    error.clear();
    return true;
}

std::uint64_t g_step_sample_ticks = 0u;
std::uint64_t g_dispatch_sample_ticks = 0u;
std::uint64_t g_irq_sample_ticks = 0u;
std::uint64_t g_clock_sample_ticks = 0u;
std::uint64_t g_device_sample_ticks = 0u;

#ifdef __3DS__
namespace {
// Adds the lifetime of the object to a counter, for sampled blocks only.
struct SampleTimer {
    std::uint64_t& total;
    std::uint64_t start;
    SampleTimer(std::uint64_t& t, bool on) noexcept
        : total(t), start(on ? svcGetSystemTick() : 0u) {}
    ~SampleTimer() { if (start != 0u) total += svcGetSystemTick() - start; }
};
}
#endif

// DR-151: guest time for some executed blocks. A slow host always reaches the
// per-block limit, so the host clock is only read again once the real time it
// showed last is used up; the guest still never runs ahead of real time. Real
// time that was not used is kept for at most one video field, which an idle
// guest may then take to reach its next interrupt.
void NativeRuntimeSession::AdvanceGuestClock(std::uint32_t blocks) noexcept {
    const std::uint64_t limit = MaxTicksPerBlock(title_profile_, state_.pc);
    if (limit == ~std::uint64_t{0u}) {
        AdvanceHostTimebase(state_, timebase_host_anchor_ns_,
                            timebase_nanosecond_remainder_, limit);
        return;
    }
    const std::uint64_t wanted = state_.pc == T->os_idle_loop ? limit
        : static_cast<std::uint64_t>(blocks) * kMm9MaxTicksPerBlock;
    if (host_ticks_unused_ < wanted) {
        ppc::PPCState clock{};
        AdvanceHostTimebase(clock, timebase_host_anchor_ns_,
                            timebase_nanosecond_remainder_, kMaxUnusedHostTicks);
        host_ticks_unused_ = std::min(host_ticks_unused_ + clock.timebase,
                                      kMaxUnusedHostTicks);
    }
    const std::uint64_t ticks = std::min(wanted, host_ticks_unused_);
    host_ticks_unused_ -= ticks;
    state_.timebase += ticks;
    if (state_.pc == T->os_idle_loop) idle_guest_ticks_ += ticks;
}

// DR-151: run blocks that need nothing from the runtime between them: no hook,
// no traced address, no idle loop, no fault, and no interrupt that has just
// become deliverable. Everything else ends the run and is handled as before.
std::uint32_t NativeRuntimeSession::RunFollowingBlocks(
    std::uint32_t max_blocks, std::string& error) {
#if defined(__arm__) && UINTPTR_MAX == UINT32_MAX
    if (title_profile_ == NativeTitleProfile::Generic ||
        !deferred_guest_callbacks_.empty() || deferred_guest_callback_active_)
        return 0u;
    std::uint32_t count = 0u, hooked = 0u;
    while (count < max_blocks) {
        const std::uint32_t pc = state_.pc;
        if (IsWatchedPc(pc)) break;
        const bool enabled = ppc::ExternalInterruptsEnabled(state_);
        const bool may_hook = hooks_.MayHook(pc);
        if (may_hook) {
            const auto status = hooks_.Dispatch(state_, error);
            if (status == ppc::GuestFunctionHookStatus::Failed) {
                following_block_failed_ = true;
                break;
            }
            if (status == ppc::GuestFunctionHookStatus::Executed) {
                ++count;
                ++hooked;
                if (!deferred_guest_callbacks_.empty() || state_.memory_fault != 0u) break;
                continue;
            }
        }
        std::uint32_t code = translated_blocks_->CachedCodeAddress(pc);
        if (code == 0u) {
            // A block that has only fallen out of the lookup cache does not end
            // the run. An unknown address does, and the dispatcher reports it.
            ppc::ResolvedBlock block{};
            std::string ignored;
            if (translated_blocks_->Resolve(pc, block, ignored) != ppc::ResolveStatus::Resolved ||
                block.guest_start != pc)
                break;
            code = block.code_address;
            translated_blocks_->CacheCodeAddress(pc, code);
        }
        if (links_enabled_) {
            // Returns to this block may now skip this loop, and the blocks it
            // runs into are counted as if they had been dispatched here.
            if (!may_hook)
                link_cache_[(pc >> 2) & (ppc::kLinkCacheEntries - 1u)] =
                    {pc, code};
            state_.link_budget = max_blocks - count - 1u;
        }
        translated_blocks_->RunBlock(code, state_);
        ++count;
        if (links_enabled_) {
            count += max_blocks - count - state_.link_budget;
            state_.link_budget = 0u;
        }
        if (state_.exception_fault != 0u) {
            error = "PPC exception runtime reported a fault while processing the translated instruction";
            following_block_failed_ = true;
            break;
        }
        if (state_.memory_fault != 0u || state_.exception_pending != 0u ||
            (!enabled && ppc::ExternalInterruptsEnabled(state_)))
            break;
    }
    blocks_executed_ += count - hooked;
    hooks_executed_ += hooked;
    if (in_interrupt_handler_) interrupt_stats_.handler_blocks += count;
    return count;
#else
    (void)max_blocks;
    (void)error;
    return 0u;
#endif
}

NativeRuntimeStepStatus NativeRuntimeSession::RunOneBlock(
    ppc::DispatchStatus& dispatch_status, std::string& error) {
    return RunBlocks(1u, dispatch_status, error);
}

NativeRuntimeStepStatus NativeRuntimeSession::RunBlocks(
    std::uint32_t max_blocks, ppc::DispatchStatus& dispatch_status,
    std::string& error) {
#ifdef __3DS__
    static unsigned sample_counter = 0u;
    const bool sampled = (++sample_counter & 63u) == 0u;
    const SampleTimer step_timer(g_step_sample_ticks, sampled);
#endif
    error.clear();
    if (!prepared_ || translated_blocks_ == nullptr) {
        error = "native runtime is not prepared";
        dispatch_status = ppc::DispatchStatus::NotFinalized;
        return NativeRuntimeStepStatus::NotPrepared;
    }
    if (!active_) {
        error = "native runtime callbacks are not activated for a 32-bit ARM target";
        dispatch_status = ppc::DispatchStatus::UnsupportedHostArchitecture;
        return NativeRuntimeStepStatus::NotActive;
    }

    // A deferred IOS callback returns through a private sentinel LR. Restore
    // the suspended PPC thread state at that boundary, retaining elapsed TBL.
    if (deferred_guest_callback_active_ &&
        state_.pc == kMm9DvdCallbackReturnSentinel) {
        std::uint8_t completed_in_use = 0xFFu;
        std::uint32_t completed_magic = 0u;
        const bool context_read =
            memory_.Read8(deferred_guest_callback_argument_ + 8u, completed_in_use) &&
            memory_.Read32(deferred_guest_callback_argument_ + 12u, completed_magic);
        std::fprintf(stderr,
                     "DR_DVDTRACE callback-return arg=%08X inuse=%02X magic=%08X readable=%u resume_pc=%08X\n",
                     deferred_guest_callback_argument_,
                     static_cast<unsigned>(completed_in_use), completed_magic,
                     context_read ? 1u : 0u, deferred_guest_callback_resume_state_.pc);
        const std::uint32_t elapsed_timebase = state_.timebase;
        state_ = deferred_guest_callback_resume_state_;
        state_.timebase = elapsed_timebase;
        deferred_guest_callback_active_ = false;
    }
    // DR_DVDTRACE: bounded observation of the retail DVD async path.
    {
        static unsigned int entry_logs = 0u;
        static unsigned int spin_logs = 0u;
        static unsigned int ioctl_logs = 0u;
        static unsigned int callback_logs = 0u;
        const std::uint32_t pc = state_.pc;
        if (title_profile_ != NativeTitleProfile::Mm9Wr9e) {
        } else if ((pc == 0x80103CC0u && entry_logs < 16u) ||
                   (pc == 0x80103D2Cu && spin_logs < 16u)) {
            std::uint32_t index = 0u, request = 0u;
            const std::uint32_t index_address =
                state_.gpr[13] - T->dvd_context_index;
            const std::uint32_t request_address =
                state_.gpr[13] - T->dvd_request_index;
            (void)memory_.Read32(index_address, index);
            (void)memory_.Read32(request_address, request);
            const std::uint32_t slot = T->dvd_context_pool + ((index & 3u) * 0x20u);
            std::uint8_t in_use = 0xFFu;
            std::uint32_t magic = 0u;
            const bool slot_read = memory_.Read8(slot + 8u, in_use) &&
                                   memory_.Read32(slot + 12u, magic);
            if (pc == 0x80103CC0u) ++entry_logs; else ++spin_logs;
            std::fprintf(stderr,
                         "DR_DVDTRACE guest pc=%08X lr=%08X r13=%08X ctx_index=%u req_index=%u slot=%08X inuse=%02X magic=%08X readable=%u queued=%zu callback_active=%u\n",
                         pc, state_.lr, state_.gpr[13], index, request, slot,
                         static_cast<unsigned>(in_use), magic, slot_read ? 1u : 0u,
                         deferred_guest_callbacks_.size(),
                         deferred_guest_callback_active_ ? 1u : 0u);
        } else if (pc == 0x8011945Cu && ioctl_logs < 16u) {
            ++ioctl_logs;
            std::fprintf(stderr,
                         "DR_DVDTRACE IOS_IoctlAsync pc=%08X lr=%08X r3=%08X r4=%08X r5=%08X r6=%08X r7=%08X r8=%08X r9=%08X r10=%08X\n",
                         pc, state_.lr, state_.gpr[3], state_.gpr[4],
                         state_.gpr[5], state_.gpr[6], state_.gpr[7],
                         state_.gpr[8], state_.gpr[9], state_.gpr[10]);
        } else if (pc == T->dvd_ioctl_callback && callback_logs < 16u) {
            ++callback_logs;
            std::fprintf(stderr,
                         "DR_DVDTRACE guest-callback pc=%08X lr=%08X r3=%08X r4=%08X r13=%08X\n",
                         pc, state_.lr, state_.gpr[3], state_.gpr[4], state_.gpr[13]);
        }
    }

    if (gx_queued_) {
        if (gx_failed_.load(std::memory_order_acquire)) TryGxRestart();
        TakeGxProgress();
    }
    const std::uint32_t timebase_at_entry = state_.timebase;
    // DR unified device clock: VI retrace, audio DMA and its DSP-side AID
    // interrupt all advance from the same guest time-base delta.
    const auto advance_devices = [&]() noexcept {
#ifdef __3DS__
        const SampleTimer device_timer(g_device_sample_ticks, sampled);
#endif
        const std::uint32_t elapsed =
            static_cast<std::uint32_t>(state_.timebase - timebase_at_entry);
        if (elapsed == 0u) return;
        memory_.AdvanceWiiVideoTimebase(elapsed);
        memory_.AdvanceWiiAiTimebase(elapsed);
        (void)audio_dma_.AdvanceTimebase(memory_, elapsed);
        if (audio_dma_.TakeAidInterrupt())
            memory_.SetWiiDspAidInterrupt();
    };

    // DR IOS/IRQ integration: service the guest IOS IPC mailbox at block boundaries.
#ifdef __3DS__
    const std::uint64_t irq_start = sampled ? svcGetSystemTick() : 0u;
#endif
    (void)ios_server_.Service(memory_);

    // Deliver enabled Wii device sources through MM9's installed low 0x500 vector.
    // Keep pending sources latched until BOTH OSExceptionInit has installed
    // the vector and OSInterruptInit has installed its callback-table pointer.
    // The retail dispatcher does not null-check the table base before indexing.
    // DR-143: sources stay latched, so skip polling while none can be taken.
    const bool interrupts_enabled = ppc::ExternalInterruptsEnabled(state_) &&
                                    state_.exception_pending == 0u;
    if (interrupts_enabled) in_interrupt_handler_ = false;
    else if (in_interrupt_handler_) ++interrupt_stats_.handler_blocks;
    const bool pending_device_interrupt = interrupts_enabled &&
        memory_.WiiAnyInterruptPending();
    // Only validate the installed vector when something is actually pending:
    // the check reads the whole vector and used to run on every block.
    const bool mm9_vector_ready =
        pending_device_interrupt && IsInstalledMm9ExternalVector(memory_);
    bool mm9_interrupt_table_ready = true;
    std::uint32_t mm9_interrupt_table = 0u;
    if (title_profile_ != NativeTitleProfile::Generic &&
        pending_device_interrupt) {
        mm9_interrupt_table_ready = IsMm9InterruptHandlerTableReady(
            memory_, mm9_interrupt_table);
        if (!mm9_interrupt_table_ready &&
            !mm9_interrupt_table_deferred_logged_) {
            std::uint32_t raw_table_pointer = 0u;
            (void)memory_.Read32(T->interrupt_table_pointer,
                                 raw_table_pointer);
            std::fprintf(stderr,
                         "MM9_IRQ_DEFERRED interrupt_table=%08X raw_pointer=%08X\n",
                         mm9_interrupt_table, raw_table_pointer);
            mm9_interrupt_table_deferred_logged_ = true;
        }
    }
    const bool vector_ready = title_profile_ == NativeTitleProfile::Generic ||
                              (mm9_vector_ready && mm9_interrupt_table_ready);
    bool delivered_external_interrupt = false;
    if (pending_device_interrupt &&
        ppc::ExternalInterruptsEnabled(state_) &&
        state_.exception_pending == 0u && vector_ready) {
        ++interrupt_stats_.delivered;
        if (memory_.WiiDspInterruptPending()) ++interrupt_stats_.dsp;
        if (memory_.WiiVideoInterruptPending()) ++interrupt_stats_.video;
        if (memory_.WiiPeInterruptPending()) ++interrupt_stats_.pixel_engine;
        if (memory_.WiiIpcInterruptPending()) ++interrupt_stats_.ipc;
        in_interrupt_handler_ = true;
        ppc::EnterExternalInterrupt(state_, state_.pc);
        if (title_profile_ == NativeTitleProfile::Generic ||
            !EmulateMm9ExternalInterruptVector(memory_, state_, error)) {
            if (error.empty())
                error = "Wii external interrupt has no verified vector implementation for this title profile";
            dispatch_status = ppc::DispatchStatus::ExceptionPending;
            return NativeRuntimeStepStatus::DispatchFailed;
        }
        delivered_external_interrupt = true;
    }

#ifdef __3DS__
    if (sampled) g_irq_sample_ticks += svcGetSystemTick() - irq_start;
#endif

    // Run deferred guest callbacks only at a normal guest-block boundary and
    // never in place of an exception/interrupt entry. The IOS hook has already
    // returned to its LR before this next boundary, so dispatch completion now
    // before another guest block can observe the still-owned DVD context.
    if (!delivered_external_interrupt && !deferred_guest_callback_active_ &&
        state_.exception_pending == 0u && !deferred_guest_callbacks_.empty()) {
        DeferredGuestCallback& next = deferred_guest_callbacks_.front();
        if (next.delay_blocks != 0u) {
            --next.delay_blocks;
        } else {
            const DeferredGuestCallback callback = next;
            deferred_guest_callbacks_.pop_front();
            deferred_guest_callback_resume_state_ = state_;
            deferred_guest_callback_active_ = true;
            deferred_guest_callback_argument_ = callback.argument;
            std::fprintf(stderr,
                         "DR_DVDTRACE callback-dispatch entry=%08X result=%08X arg=%08X resume_pc=%08X remaining=%zu\n",
                         callback.entry, callback.result, callback.argument,
                         deferred_guest_callback_resume_state_.pc,
                         deferred_guest_callbacks_.size());
            state_.gpr[3] = callback.result;
            state_.gpr[4] = callback.argument;
            state_.lr = kMm9DvdCallbackReturnSentinel;
            state_.pc = callback.entry;
        }
    }

    const std::uint32_t pc_at_entry = state_.pc;

    // DR-139: inspect the sorted MM9 OS callback-list walk on the real 3DS.
    // The New 3DS stalled at 0x800F65AC; capture both list links and the
    // node-order comparison operands before/after each translated block.
    Mm9StartupListTraceSample list_trace{};
    const bool capture_mm9_startup_list =
        title_profile_ == NativeTitleProfile::Mm9Wr9e &&
        pc_at_entry >= 0x800F658Cu && pc_at_entry <= 0x800F6610u;
    if (capture_mm9_startup_list) {
        list_trace.pc_before = pc_at_entry;
        list_trace.lr = state_.lr;
        list_trace.cr_before = state_.cr;
        list_trace.r3 = state_.gpr[3];
        list_trace.r5 = state_.gpr[5];
        list_trace.root_address = state_.gpr[13] - 0x5BE8u;
        const auto read_trace_word = [this, &list_trace](
            std::uint32_t address, std::uint32_t bit,
            std::uint32_t& destination) noexcept {
            if (address <= 0xFFFFFFFCu && memory_.Read32(address, destination))
                list_trace.read_mask |= bit;
        };
        read_trace_word(list_trace.root_address, 0x01u, list_trace.root_head);
        if (list_trace.root_address <= 0xFFFFFFFBu)
            read_trace_word(list_trace.root_address + 4u, 0x02u,
                            list_trace.root_tail);
        if (list_trace.r5 != 0u && list_trace.r5 <= 0xFFFFFFF3u) {
            read_trace_word(list_trace.r5 + 4u, 0x04u, list_trace.node_key);
            read_trace_word(list_trace.r5 + 8u, 0x08u, list_trace.node_next);
            read_trace_word(list_trace.r5 + 12u, 0x10u, list_trace.node_prev);
        }
        if (list_trace.r3 != 0u && list_trace.r3 <= 0xFFFFFFFBu)
            read_trace_word(list_trace.r3 + 4u, 0x20u,
                            list_trace.candidate_key);
    }

    {
#ifdef __3DS__
        const SampleTimer dispatch_timer(g_dispatch_sample_ticks, sampled);
#endif
        // A following block of the last call may have raised the exception.
        if (state_.exception_pending != 0u) {
            dispatch_status = ppc::DispatchStatus::ExceptionPending;
            error = "guest exception is pending for the host/HLE exception handler";
        } else {
            dispatch_status = ppc::DispatchOneBlock(state_, *translated_blocks_,
                                                    error, &hooks_);
        }
    }
    if (capture_mm9_startup_list) {
        list_trace.pc_after = state_.pc;
        list_trace.cr_after = state_.cr;
        list_trace.r0_after = state_.gpr[0];
        list_trace.r4_after = state_.gpr[4];
        list_trace.dispatch_status = static_cast<std::uint32_t>(dispatch_status);
        mm9_startup_list_trace_[mm9_startup_list_trace_next_] = list_trace;
        mm9_startup_list_trace_next_ =
            (mm9_startup_list_trace_next_ + 1u) % kMm9StartupListTraceCapacity;
        if (mm9_startup_list_trace_count_ < kMm9StartupListTraceCapacity)
            ++mm9_startup_list_trace_count_;
    }
    // DR-110: inspect state after the translated retail DVD blocks execute.
    {
        static unsigned int after_logs = 0u;
        const std::uint32_t pc = pc_at_entry;
        const bool watched =
            pc == 0x80103CC0u || pc == 0x80103D10u ||
            pc == 0x80103D20u || pc == 0x80103D30u ||
            pc == 0x80103D40u || pc == 0x80103D50u ||
            pc == 0x80103D74u || pc == 0x80103DA0u ||
            pc == 0x80103DC0u || pc == 0x80103DE0u;
        if (title_profile_ == NativeTitleProfile::Mm9Wr9e &&
            watched && after_logs < 80u) {
            std::uint8_t byte_at_r6 = 0xFFu;
            std::uint32_t word_at_r6 = 0u;
            const bool r6_read = state_.gpr[6] != 0u &&
                memory_.Read8(state_.gpr[6] + 8u, byte_at_r6) &&
                memory_.Read32(state_.gpr[6] + 12u, word_at_r6);
            const std::uint32_t index_address =
                state_.gpr[13] - T->dvd_context_index;
            const std::uint32_t request_address =
                state_.gpr[13] - T->dvd_request_index;
            std::uint32_t ctx_index = 0xFFFFFFFFu;
            std::uint32_t req_index = 0xFFFFFFFFu;
            (void)memory_.Read32(index_address, ctx_index);
            (void)memory_.Read32(request_address, req_index);
            std::fprintf(stderr,
                "DR_DVDTRACE_AFTER from=%08X next=%08X status=%u "
                "CR=%08X r0=%08X r5=%08X r6=%08X r8=%08X r9=%08X "
                "ctx=%u req=%u r6_inuse=%02X r6_magic=%08X r6read=%u\n",
                pc, state_.pc, static_cast<unsigned>(dispatch_status),
                state_.cr, state_.gpr[0], state_.gpr[5], state_.gpr[6],
                state_.gpr[8], state_.gpr[9], ctx_index, req_index,
                static_cast<unsigned>(byte_at_r6), word_at_r6,
                r6_read ? 1u : 0u);
            ++after_logs;
        }
    }

    // The first DCFlushRange during __OSInitAudioSystem executes `sc`.
    // OSInit installed a tiny guest system-call vector at 0x80000C00. Its
    // source block is already in the MM9 AOT image. Run that real handler;
    // its final rfi restores SRR0/SRR1 and resumes after the `sc` instruction.
    // This is deliberately restricted to the verified MM9 system-call vector.
    if (dispatch_status == ppc::DispatchStatus::ExceptionPending &&
        state_.exception_pending != 0u &&
        state_.exception_kind == static_cast<std::uint32_t>(
            ppc::PPCExceptionKind::SystemCall) &&
        state_.exception_vector == 0x00000C00u &&
        state_.pc == 0x00000C00u) {
        if (!IsInstalledMm9SystemCallVector(memory_)) {
            error = "Wii system-call exception reached, but the expected OSInit vector "
                    "was not installed at 0x80000C00";
            return NativeRuntimeStepStatus::DispatchFailed;
        }
        if (!ppc::AcknowledgePendingException(state_)) {
            error = "could not acknowledge the validated Wii system-call vector";
            return NativeRuntimeStepStatus::DispatchFailed;
        }
        state_.pc = T->system_call_vector;
        dispatch_status = ppc::DispatchOneBlock(state_, *translated_blocks_, error,
                                                &hooks_);
    }

    std::uint32_t following = 0u;
    if (dispatch_status == ppc::DispatchStatus::Executed ||
        dispatch_status == ppc::DispatchStatus::GuestHookExecuted) {
        if (dispatch_status == ppc::DispatchStatus::Executed) ++blocks_executed_;
        else ++hooks_executed_;
#ifdef __3DS__
        const SampleTimer dispatch_timer(g_dispatch_sample_ticks, sampled);
#endif
        if (max_blocks > 1u) following = RunFollowingBlocks(max_blocks - 1u, error);
        memory_.FlushGp();
        if (gx_queued_) gx_ring_.Publish();
        if (following_block_failed_) {
            following_block_failed_ = false;
            dispatch_status = state_.exception_fault != 0u
                ? ppc::DispatchStatus::ExceptionFault : ppc::DispatchStatus::GuestHookFailed;
            return NativeRuntimeStepStatus::DispatchFailed;
        }
    }

    if (dispatch_status == ppc::DispatchStatus::Executed) {
        {
#ifdef __3DS__
            const SampleTimer clock_timer(g_clock_sample_ticks, sampled);
#endif
            AdvanceGuestClock(1u + following);
        }
        advance_devices();
        return NativeRuntimeStepStatus::Executed;
    }
    if (dispatch_status == ppc::DispatchStatus::GuestHookExecuted) {
        {
#ifdef __3DS__
            const SampleTimer clock_timer(g_clock_sample_ticks, sampled);
#endif
            AdvanceGuestClock(1u + following);
        }
        advance_devices();
        return NativeRuntimeStepStatus::GuestHookExecuted;
    }
    return NativeRuntimeStepStatus::DispatchFailed;
}

void NativeRuntimeSession::Shutdown() noexcept {
    if (cnt_bridge_)
        cnt_bridge_->Unregister();
    cnt_bridge_.reset();
    cnt_api_.reset();
    content_store_ = nullptr;
    dlc_store_ = nullptr;
    coop_.Restarted();
    ios_server_ = ios::IosServer{};
    hooks_ = ppc::GuestFunctionHookTable{};
    linked_image_ = links_enabled_ = false;
    no_link_entries_.clear();
    link_cache_.clear();
    translated_blocks_.reset();
    compilation_ = ppc::RecompileResult{};
    gx_queued_ = false;
    gx_lead_ = 0u;
    gx_room_wait_ = nullptr;
    gx_finishes_signalled_ = 0u;
    memory_.SetWiiGpFifoWriteSink(nullptr, nullptr);
    memory_.SetWiiDspAudioDmaCallbacks(nullptr, nullptr, nullptr);
    memory_.SetWiiDspMailboxCallbacks(nullptr, nullptr, nullptr);
    memory_.Clear();
    gx_fifo_.Reset();
    gx_bp_state_.Reset();
    gx_vertex_decoder_.Reset();
    gx_xf_loads_seen_ = 0u;
    audio_dma_.Reset();
    dsp_ax_hle_.Reset();
    gx_display_list_stats_ = {};
    gx_display_list_depth_ = 0u;
    gx_display_list_bytes_this_write_ = 0u;
    interrupt_stats_ = {};
    in_interrupt_handler_ = false;
    mm9_startup_list_trace_ = {};
    mm9_startup_list_trace_next_ = 0u;
    mm9_startup_list_trace_count_ = 0u;
    state_ = ppc::PPCState{};
    required_executable_bytes_ = 0u;
    prepared_ = false;
    active_ = false;
    title_profile_ = NativeTitleProfile::Generic;
    idle_skip_ticks_total_ = 0u;
    mm9_home_button_bootstraps_bypassed_ = 0u;
    deferred_guest_callbacks_.clear();
    deferred_guest_callback_resume_state_ = ppc::PPCState{};
    deferred_guest_callback_active_ = false;
    mm9_interrupt_table_deferred_logged_ = false;
}

void NativeRuntimeSession::OnWiiGpFifoWrite(
    void* context, const std::uint8_t* bytes, std::size_t length) noexcept
{
    if (context == nullptr)
        return;
    auto* session = static_cast<NativeRuntimeSession*>(context);
    if (session->gx_queued_) {
        // Looked at first: palettes and guards must be in place before the
        // executor can see the command that needs them.
        const std::uint32_t finishes = session->gx_finishes_queued_;
        session->gx_last_write_ = static_cast<std::uint32_t>(session->state_.timebase);
        session->gx_scanner_.Feed(bytes, length);
        while (!session->gx_ring_.Push(bytes, static_cast<std::uint32_t>(length))) {
            ++session->gx_queue_stats_.full_waits;
            session->WaitForGxExecutor();
        }
        if (finishes != session->gx_finishes_queued_) session->gx_ring_.Publish();
        return;
    }
    // DR-152: this runs for every one to eight byte store to the pipe, so
    // remember only the counters compared below, not all 120 bytes of them.
    const gx::GxFifoStats& after = session->gx_fifo_.stats();
    const std::uint64_t draw_done = after.draw_done_requests;
    const std::uint64_t tokens = after.token_writes;
    const std::uint64_t token_interrupts = after.token_interrupts;
    (void)session->gx_fifo_.Feed(bytes, length);
    // Rendering here is synchronous, so draw-done and tokens complete as soon
    // as the parser reaches them (display lists included).
    if (after.draw_done_requests != draw_done) {
        session->memory_.SignalWiiPeFinish();
        ++session->gx_finishes_signalled_;
    }
    if (after.token_writes != tokens)
        session->memory_.SignalWiiPeToken(
            session->gx_fifo_.pe_token(),
            after.token_interrupts != token_interrupts);
}

void NativeRuntimeSession::WaitForGxExecutor() noexcept
{
    gx_ring_.Publish();
    if (gx_room_wait_ != nullptr) gx_room_wait_(gx_room_context_);
    else (void)ProcessGxQueue(4096u);
}

void NativeRuntimeSession::OnGxUses(void* context, std::uint32_t address,
                                    std::uint32_t bytes) noexcept
{
    auto& ranges = static_cast<NativeRuntimeSession*>(context)->gx_ranges_;
    // Draws alternate between a few textures. One missed repeat costs little.
    const std::size_t first = ranges.size() > 16u ? ranges.size() - 16u : 0u;
    for (std::size_t i = ranges.size(); i-- > first;)
        if (ranges[i].address == address && ranges[i].bytes >= bytes) return;
    ranges.push_back({address, bytes});
}

void NativeRuntimeSession::OnGxPalette(void* context, std::uint32_t address,
                                       std::uint32_t bytes) noexcept
{
    auto* session = static_cast<NativeRuntimeSession*>(context);
    std::array<std::uint8_t, 512> part{};
    for (std::uint32_t at = 0u; at < bytes;) {
        const std::uint32_t size = std::min<std::uint32_t>(bytes - at, part.size());
        // The game's own view, not that of the picture being drawn.
        (void)ReadGuestMemory(context, address + at, part.data(), size);
        for (;;) {
            // Version 7: no room although every command was carried out before the
            // attempt: the two sides disagree, and nobody would ever make room.
            session->gx_ring_.Publish();
            const bool idle = session->GxExecutorIdle();
            if (session->gx_palettes_.Push(part.data(), size)) break;
            if (idle) {
                session->gx_failed_.store(true, std::memory_order_release);
                return;
            }
            session->WaitForGxExecutor();
        }
        at += size;
    }
    session->gx_palettes_.Publish();
}

bool NativeRuntimeSession::TakeGxPalette(void* context, std::uint32_t address,
                                         void* destination, std::size_t length)
{
    auto* session = static_cast<NativeRuntimeSession*>(context);
    if (!session->gx_queued_)
        return ReadGuestMemoryForGx(context, address, destination, length);
    auto* out = static_cast<std::uint8_t*>(destination);
    while (length != 0u) {
        const std::uint8_t* bytes = nullptr;
        const std::uint32_t part = std::min<std::uint32_t>(
            session->gx_palettes_.Peek(bytes), static_cast<std::uint32_t>(length));
        if (part == 0u) {
            session->gx_failed_.store(true, std::memory_order_release);
            return false;
        }
        std::memcpy(out, bytes, part);
        session->gx_palettes_.Pop(part);
        out += part;
        length -= part;
    }
    return true;
}

void NativeRuntimeSession::OnGxDrawDoneQueued(void* context, bool known) noexcept
{
    auto* session = static_cast<NativeRuntimeSession*>(context);
    const std::uint32_t epoch = ++session->gx_finishes_queued_;
    if (!known || session->gx_lead_ == 0u) {
        session->gx_finishes_unknown_ = epoch;
        ++session->gx_queue_stats_.unknown;
    } else {
        std::uint32_t bytes = 0u;
        for (const GxRange& range : session->gx_ranges_) {
            session->memory_.GuardForGx(range.address, range.bytes, epoch);
            bytes += range.bytes;
        }
        session->gx_queue_stats_.guarded_bytes = bytes;
    }
    session->gx_ranges_.clear();
}

std::uint32_t NativeRuntimeSession::OnGxGuardWait(void* context, std::uint32_t epoch) noexcept
{
    auto* session = static_cast<NativeRuntimeSession*>(context);
    for (;;) {
        session->gx_ring_.Publish();
        const bool idle = session->GxExecutorIdle(); // before the look at its result
        const std::uint32_t done = session->gx_finishes_.load(std::memory_order_acquire);
        if (static_cast<std::int32_t>(done - epoch) >= 0) return done;
        // Version 7: a picture that will never be finished is not waited for.
        if (idle) {
            session->gx_failed_.store(true, std::memory_order_release);
            return epoch;
        }
        session->WaitForGxExecutor();
    }
}

NativeRuntimeSession::GxQueueStats NativeRuntimeSession::gx_queue_stats() const noexcept
{
    GxQueueStats stats = gx_queue_stats_;
    stats.guard_waits = memory_.gx_guard_waits();
    stats.guard_kept = memory_.gx_guard_kept();
    return stats;
}

bool NativeRuntimeSession::StartGxQueue(void* context, GxRoomWait room,
                                        std::uint32_t lead) noexcept
{
    if (gx_queued_) return true;
    if (!gx_fifo_.AtCommandBoundary() || !gx_ring_.Allocate() ||
        !gx_palettes_.Allocate())
        return false;
    gx_ring_.Reset();
    gx_palettes_.Reset();
    const gx::GxFifoStats& stats = gx_fifo_.stats();
    gx_finishes_seen_ = static_cast<std::uint32_t>(stats.draw_done_requests);
    gx_tokens_seen_ = static_cast<std::uint32_t>(stats.token_writes);
    gx_token_interrupts_seen_ = static_cast<std::uint32_t>(stats.token_interrupts);
    gx_finishes_.store(gx_finishes_seen_, std::memory_order_relaxed);
    gx_tokens_.store(gx_tokens_seen_, std::memory_order_relaxed);
    gx_token_interrupts_.store(gx_token_interrupts_seen_, std::memory_order_relaxed);
    gx_finishes_queued_ = gx_finishes_unknown_ = gx_finishes_seen_;
    gx_failed_.store(false, std::memory_order_relaxed);
    gx_restart_.store(0u, std::memory_order_relaxed);
    gx_restart_done_.store(0u, std::memory_order_relaxed);
    gx_ranges_.clear();
    gx_ranges_.reserve(1024u);
    gx_scanner_.Reset({this, &NativeRuntimeSession::OnGxUses,
                       &NativeRuntimeSession::OnGxPalette,
                       &NativeRuntimeSession::OnGxDrawDoneQueued,
                       &NativeRuntimeSession::ReadGuestMemory}, gx_fifo_);
    gx_lead_ = lead != 0u && memory_.StartGxGuard(this, &NativeRuntimeSession::OnGxGuardWait,
                                                  gx_finishes_seen_) ? lead : 0u;
    gx_queue_stats_ = {};
    gx_room_context_ = context;
    gx_room_wait_ = room;
    gx_queued_ = true;
    return true;
}

void NativeRuntimeSession::StopGxQueue() noexcept
{
    if (!gx_queued_) return;
    gx_ring_.Publish();
    while (ProcessGxQueue(gx::GxByteRing::kBytes) != 0u) {}
    TakeGxProgress();
    memory_.StopGxGuard();
    gx_lead_ = 0u;
    gx_queued_ = false;
    gx_room_wait_ = nullptr;
}

std::uint32_t NativeRuntimeSession::ProcessGxQueue(std::uint32_t max_bytes) noexcept
{
    std::uint32_t done = 0u;
    while (done < max_bytes) {
        const std::uint8_t* bytes = nullptr;
        const std::uint32_t length =
            std::min<std::uint32_t>(gx_ring_.Peek(bytes), 4096u);
        // After the look at the ring: bytes from behind a restart are visible
        // only together with the restart itself.
        if (gx_restart_.load(std::memory_order_acquire) !=
            gx_restart_done_.load(std::memory_order_relaxed)) {
            RestartGxExecutor();
            continue;
        }
        if (length == 0u) break;
        if (!gx_fifo_.Feed(bytes, length)) gx_failed_.store(true, std::memory_order_release);
        // Reported first: an empty ring means that everything is known.
        ReportGxProgress();
        gx_ring_.Pop(length);
        done += length;
    }
    return done;
}

// Version 7. An error in the command stream used to be final: the executor threw
// away everything that followed, no picture was finished again and the game
// waited for one without end. Now both sides agree on a place to go on from.
// The game itself is not touched.
bool NativeRuntimeSession::GxExecutorIdle() const noexcept
{
    return gx_failed_.load(std::memory_order_acquire) ||
           (gx_restart_.load(std::memory_order_relaxed) ==
                gx_restart_done_.load(std::memory_order_acquire) &&
            gx_ring_.waiting() == 0u);
}

// The game's side. Commands may only be dropped up to the beginning of one.
void NativeRuntimeSession::TryGxRestart() noexcept
{
    const std::uint32_t request = gx_restart_.load(std::memory_order_relaxed);
    if (request != gx_restart_done_.load(std::memory_order_acquire)) return;
    if (!gx_scanner_.AtCommandBoundary()) {
        // The scanner lost its place as well, or a command is still being
        // written. A game that has been silent for a video frame has finished
        // what it was writing.
        constexpr std::uint32_t kQuiet = 60750000u / 60u;
        if (static_cast<std::uint32_t>(state_.timebase) - gx_last_write_ < kQuiet) return;
    }
    gx_scanner_.Resync();
    gx_ranges_.clear();
    gx_ring_.Publish();
    gx_palettes_.Publish();
    gx_restart_at_ = gx_ring_.written();
    gx_restart_palettes_ = gx_palettes_.written();
    gx_restart_finishes_ = gx_finishes_queued_;
    gx_restart_cp_ = gx_scanner_.cp();
    gx_restart_bp_ = gx_scanner_.bp();
    ++gx_queue_stats_.restarts;
    gx_restart_.store(request + 1u, std::memory_order_release);
}

// The executor's side.
void NativeRuntimeSession::RestartGxExecutor() noexcept
{
    gx_ring_.SkipTo(gx_restart_at_);
    gx_palettes_.SkipTo(gx_restart_palettes_);
    gx_fifo_.Restart(gx_restart_cp_, gx_restart_bp_, gx_restart_finishes_);
    gx_failed_.store(false, std::memory_order_release);
    ReportGxProgress();
    gx_restart_done_.store(gx_restart_.load(std::memory_order_relaxed),
                           std::memory_order_release);
}

bool NativeRuntimeSession::RepeatGxFinish() noexcept
{
    if (!gx_queued_ || gx_ring_.waiting() != 0u ||
        gx_finishes_.load(std::memory_order_acquire) != gx_finishes_queued_ ||
        gx_finishes_seen_ != gx_finishes_queued_)
        return false;
    memory_.SignalWiiPeFinish();
    return true;
}

void NativeRuntimeSession::ReportGxProgress() noexcept
{
    const gx::GxFifoStats& stats = gx_fifo_.stats();
    const auto tokens = static_cast<std::uint32_t>(stats.token_writes);
    if (tokens != gx_tokens_.load(std::memory_order_relaxed)) {
        gx_token_value_.store(gx_fifo_.pe_token(), std::memory_order_relaxed);
        gx_token_interrupts_.store(static_cast<std::uint32_t>(stats.token_interrupts),
                                   std::memory_order_relaxed);
        gx_tokens_.store(tokens, std::memory_order_release);
    }
    const auto finishes = static_cast<std::uint32_t>(stats.draw_done_requests);
    if (finishes != gx_finishes_.load(std::memory_order_relaxed))
        gx_finishes_.store(finishes, std::memory_order_release);
}

std::uint32_t NativeRuntimeSession::GxFinishesAllowed(std::uint32_t done) const noexcept
{
    const auto ahead = [done](std::uint32_t value) {
        return static_cast<std::int32_t>(value - done);
    };
    if (gx_scanner_.broken()) return done;
    std::int32_t extra = std::min(ahead(gx_finishes_queued_),
                                  static_cast<std::int32_t>(gx_lead_));
    // Not past a picture whose memory is not guarded.
    if (ahead(gx_finishes_unknown_) > 0)
        extra = std::min(extra, ahead(gx_finishes_unknown_) - 1);
    return done + static_cast<std::uint32_t>(std::max(extra, std::int32_t{0}));
}

bool NativeRuntimeSession::gx_finish_withheld() const noexcept
{
    const std::uint32_t done = gx_finishes_.load(std::memory_order_acquire);
    return gx_queued_ && !gx_scanner_.broken() && GxFinishesAllowed(done) != gx_finishes_queued_;
}

void NativeRuntimeSession::TakeGxProgress() noexcept
{
    const std::uint32_t done = gx_finishes_.load(std::memory_order_acquire);
    std::uint32_t finishes = done;
    if (gx_lead_ != 0u) {
        memory_.GxFinished(done);
        finishes = GxFinishesAllowed(done);
        if (static_cast<std::int32_t>(finishes - gx_finishes_seen_) < 0)
            finishes = gx_finishes_seen_;
        if (finishes != gx_finishes_seen_ && finishes != done) ++gx_queue_stats_.early;
    }
    const std::uint32_t tokens = gx_tokens_.load(std::memory_order_acquire);
    if (tokens != gx_tokens_seen_) {
        const std::uint32_t interrupts =
            gx_token_interrupts_.load(std::memory_order_relaxed);
        memory_.SignalWiiPeToken(
            static_cast<std::uint16_t>(gx_token_value_.load(std::memory_order_relaxed)),
            interrupts != gx_token_interrupts_seen_);
        gx_tokens_seen_ = tokens;
        gx_token_interrupts_seen_ = interrupts;
    }
    if (finishes != gx_finishes_seen_) {
        gx_finishes_signalled_ += finishes - gx_finishes_seen_;
        gx_finishes_seen_ = finishes;
        memory_.SignalWiiPeFinish();
    }
}

bool NativeRuntimeSession::OnGxDisplayList(
    void* context, const gx::GxEvent& display_list) noexcept
{
    if (context == nullptr || display_list.type != gx::GxEventType::DisplayList)
        return false;

    auto* session = static_cast<NativeRuntimeSession*>(context);
    if (session->gx_display_list_depth_ == 0u)
        session->gx_display_list_bytes_this_write_ = 0u;
    const std::uint64_t end = static_cast<std::uint64_t>(display_list.address) +
                              static_cast<std::uint64_t>(display_list.length);
    if (end > (static_cast<std::uint64_t>(UINT32_MAX) + 1u) ||
        session->gx_display_list_depth_ >= kMaxGxDisplayListDepth ||
        display_list.length > kMaxGxDisplayListBytesPerWrite -
            session->gx_display_list_bytes_this_write_) {
        ++session->gx_display_list_stats_.failures;
        return false;
    }

    ++session->gx_display_list_stats_.calls;
    session->gx_display_list_bytes_this_write_ += display_list.length;
    ++session->gx_display_list_depth_;
    if (session->gx_display_list_depth_ > session->gx_display_list_stats_.max_depth)
        session->gx_display_list_stats_.max_depth = session->gx_display_list_depth_;

    std::array<std::uint8_t, kGxDisplayListReadChunkBytes> buffer{};
    std::uint32_t offset = 0u;
    bool success = true;
    while (offset < display_list.length) {
        const std::size_t remaining =
            static_cast<std::size_t>(display_list.length - offset);
        const std::size_t chunk = remaining < buffer.size() ? remaining : buffer.size();
        const std::uint32_t address = display_list.address + offset;
        if (!ReadGuestMemory(session, address, buffer.data(), chunk) ||
            !session->gx_fifo_.Feed(buffer.data(), chunk)) {
            success = false;
            break;
        }
        session->gx_display_list_stats_.bytes_read += chunk;
        offset += static_cast<std::uint32_t>(chunk);
    }

    if (success && !session->gx_fifo_.AtCommandBoundary())
        success = false;
    --session->gx_display_list_depth_;
    if (!success)
        ++session->gx_display_list_stats_.failures;
    return success;
}

void NativeRuntimeSession::OnWiiDspAudioDmaWrite(
    void* context, std::uint32_t address, std::uint16_t value) noexcept
{
    if (context == nullptr)
        return;
    auto* session = static_cast<NativeRuntimeSession*>(context);
    session->audio_dma_.OnRegisterWrite(address, value);
}

bool NativeRuntimeSession::OnWiiDspAudioDmaRead(
    void* context, std::uint32_t address, std::uint16_t& value) noexcept
{
    if (context == nullptr)
        return false;
    auto* session = static_cast<NativeRuntimeSession*>(context);
    return session->audio_dma_.ReadRegister(address, value);
}

struct NativeRuntimeSession::SoundHeld {
    explicit SoundHeld(NativeRuntimeSession& session) noexcept : session_(session) {
        if (session_.sound_lock_ != nullptr) session_.sound_lock_(session_.sound_lock_context_);
    }
    ~SoundHeld() {
        if (session_.sound_unlock_ != nullptr)
            session_.sound_unlock_(session_.sound_lock_context_);
    }
    SoundHeld(const SoundHeld&) = delete;
    SoundHeld& operator=(const SoundHeld&) = delete;
    NativeRuntimeSession& session_;
};

void NativeRuntimeSession::OnWiiDspMailboxWrite(
    void* context, std::uint32_t address, std::uint16_t value) noexcept
{
    if (context == nullptr)
        return;
    auto* session = static_cast<NativeRuntimeSession*>(context);
    const SoundHeld held(*session);
    session->dsp_ax_hle_.OnRegisterWrite(session->memory_, address, value);
    session->memory_.SetWiiDspMailInterrupt(
        session->dsp_ax_hle_.has_interrupt_pending_mail());

    // Caller LR is more precise than the harness's translated-block-entry
    // counters: it identifies the exact retail call site that wrote a mailbox
    // half (notably 0x8010E6A0 for the first 0x80F4A001 upload header).
    if (address == 0xCC005000u || address == 0xCC005002u) {
        static std::uint64_t write_logs = 0u;
        if (write_logs < 128u) {
            ++write_logs;
            const auto& stats = session->dsp_ax_hle_.stats();
            std::fprintf(stderr,
                         "MM9_DSP_MMIO_WRITE n=%llu pc=%08X lr=%08X addr=%08X value=%04X cpu_mails=%llu\n",
                         static_cast<unsigned long long>(write_logs),
                         session->state_.pc, session->state_.lr, address,
                         static_cast<unsigned>(value),
                         static_cast<unsigned long long>(stats.cpu_mails_received));
        }
    }
}

bool NativeRuntimeSession::OnWiiDspMailboxRead(
    void* context, std::uint32_t address, std::uint16_t& value) noexcept
{
    if (context == nullptr)
        return false;
    auto* session = static_cast<NativeRuntimeSession*>(context);
    const SoundHeld held(*session);
    const bool handled = session->dsp_ax_hle_.ReadRegister(address, value);
    session->memory_.SetWiiDspMailInterrupt(
        session->dsp_ax_hle_.has_interrupt_pending_mail());

    // Record the exact caller of output-mailbox reads. In the retail task
    // uploader, LR=0x8010E684 is the availability poll and LR=0x8010E690 is
    // the following 32-bit mail read. This avoids treating block-entry
    // counters as proof that an interior instruction executed.
    if (address == 0xCC005004u || address == 0xCC005006u) {
        static std::uint64_t read_logs = 0u;
        if (read_logs < 256u) {
            ++read_logs;
            const auto& stats = session->dsp_ax_hle_.stats();
            std::fprintf(stderr,
                         "MM9_DSP_MMIO_READ n=%llu pc=%08X lr=%08X addr=%08X handled=%u value=%04X pending=%u consumed=%llu\n",
                         static_cast<unsigned long long>(read_logs),
                         session->state_.pc, session->state_.lr, address,
                         handled ? 1u : 0u,
                         handled ? static_cast<unsigned>(value) : 0u,
                         session->dsp_ax_hle_.has_pending_mail() ? 1u : 0u,
                         static_cast<unsigned long long>(stats.dsp_mails_consumed));
        }
    }
    return handled;
}

void NativeRuntimeSession::OnGxDrawData(
    void* context, const gx::GxEvent& draw, const std::uint8_t* bytes,
    std::size_t length, std::size_t offset, bool final_chunk) noexcept
{
    if (context == nullptr)
        return;
    auto* session = static_cast<NativeRuntimeSession*>(context);
    if (offset == 0u) {
        std::array<gx::GxTlutLoad, gx::GxFifo::kTextureUnitCount> palettes{};
        const std::size_t palette_count = session->gx_fifo_.ActiveTlutLoads(palettes);
        const gx::GxFifo::BpSet changes = session->gx_fifo_.TakeBpChanges();
        session->gx_bp_state_.Decode(session->gx_fifo_.bp(), palettes.data(),
                                     palette_count, &changes);
        session->gx_vertex_decoder_.SetGuestMemoryReader(
            session, &NativeRuntimeSession::ReadGuestMemory);
        // XF changes far less often than draws are made.
        const auto& loads = session->gx_fifo_.stats();
        const std::uint64_t xf_loads = loads.xf_loads + loads.indexed_xf_loads + 1u;
        if (session->gx_xf_loads_seen_ != xf_loads) {
            session->gx_xf_loads_seen_ = xf_loads;
            session->gx_vertex_decoder_.SetXfRegisters(session->gx_fifo_.xf());
        }
        (void)session->gx_vertex_decoder_.BeginDraw(draw, session->gx_fifo_.cp());
    }
    (void)session->gx_vertex_decoder_.Feed(bytes, length, offset, final_chunk);
    if (session->gx_draw_callback_ != nullptr)
        session->gx_draw_callback_(session->gx_draw_callback_context_, draw,
                                   bytes, length, offset, final_chunk);
}

bool NativeRuntimeSession::ReadGuestMemoryForGx(void* context,
                                                  std::uint32_t address,
                                                  void* destination,
                                                  std::size_t length)
{
    if (address >= gx::GxFifo::kTmemBase)
        return context != nullptr &&
               static_cast<NativeRuntimeSession*>(context)->gx_fifo_.ReadTmem(
                   address, destination, length);
    if (context != nullptr && destination != nullptr &&
        (static_cast<NativeRuntimeSession*>(context)->memory_.ReadRamBytes(
             address < 0x20000000u ? address | 0x80000000u : address,
             static_cast<std::uint8_t*>(destination), length) ||
         ReadGuestMemory(context, address, destination, length))) {
        auto* session = static_cast<NativeRuntimeSession*>(context);
        if (session->gx_lead_ != 0u)
            session->memory_.PatchForGx(address, static_cast<std::uint8_t*>(destination), length,
                session->gx_finishes_.load(std::memory_order_relaxed) + 1u);
        return true;
    }
    return false;
}

bool NativeRuntimeSession::WriteGuestMemoryForGx(void* context,
                                                 std::uint32_t address,
                                                 const std::uint8_t* source,
                                                 std::size_t length) noexcept
{
    if (address < 0x20000000u)
        address |= 0x80000000u;
    if (context != nullptr && source != nullptr &&
        static_cast<NativeRuntimeSession*>(context)->memory_.WriteBytesForGx(
            address, source, length))
        return true;
    return false;
}

bool NativeRuntimeSession::ReadGuestMemory(void* context,
                                           std::uint32_t address,
                                           void* destination,
                                           std::size_t length) {
    if (context == nullptr || (destination == nullptr && length != 0u))
        return false;
    NativeRuntimeSession* session = static_cast<NativeRuntimeSession*>(context);
    std::uint8_t* out = static_cast<std::uint8_t*>(destination);
    for (std::size_t i = 0; i < length; ++i) {
        if (i > std::numeric_limits<std::uint32_t>::max() - address)
            return false;
        const std::uint32_t current = address + static_cast<std::uint32_t>(i);
        // Whole blocks where possible (GX physical addresses included).
        constexpr std::size_t kBlock = 32u;
        if (length - i >= kBlock && current <= 0xFFFFFFFFu - kBlock &&
            session->memory_.CopyFromRam(
                current < 0x20000000u ? current | 0x80000000u : current,
                out + i, kBlock)) {
            i += kBlock - 1u;
            continue;
        }
        if (session->memory_.Read8(current, out[i]))
            continue;
        // GX CP array bases may contain the Wii physical MEM1/MEM2 address;
        // the guest CPU view uses the corresponding cached 0x8/0x9 alias.
        if (current < 0x20000000u &&
            session->memory_.Read8(current | 0x80000000u, out[i]))
            continue;
        return false;
    }
    return true;
}

bool NativeRuntimeSession::WriteGuestMemory(void* context,
                                            std::uint32_t address,
                                            const void* source,
                                            std::size_t length) {
    if (context == nullptr || (source == nullptr && length != 0u))
        return false;
    NativeRuntimeSession* session = static_cast<NativeRuntimeSession*>(context);
    const std::uint8_t* in = static_cast<const std::uint8_t*>(source);
    for (std::size_t i = 0; i < length; ++i) {
        if (i > std::numeric_limits<std::uint32_t>::max() - address)
            return false;
        const std::uint32_t current = address + static_cast<std::uint32_t>(i);
        constexpr std::size_t kBlock = 32u;
        if (length - i >= kBlock && current <= 0xFFFFFFFFu - kBlock &&
            session->memory_.CopyToRam(current, in + i, kBlock)) {
            i += kBlock - 1u;
            continue;
        }
        if (!session->memory_.Write8(current, in[i]))
            return false;
    }
    return true;
}

const char* NativeRuntimeSession::StepStatusName(
    NativeRuntimeStepStatus status) noexcept {
    switch (status) {
    case NativeRuntimeStepStatus::NotPrepared: return "NotPrepared";
    case NativeRuntimeStepStatus::NotActive: return "NotActive";
    case NativeRuntimeStepStatus::Executed: return "Executed";
    case NativeRuntimeStepStatus::GuestHookExecuted: return "GuestHookExecuted";
    case NativeRuntimeStepStatus::DispatchFailed: return "DispatchFailed";
    }
    return "Unknown";
}

} // namespace runtime
} // namespace double_rock

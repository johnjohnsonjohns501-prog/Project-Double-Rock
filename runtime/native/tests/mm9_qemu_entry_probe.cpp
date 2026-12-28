#include "double_rock/native_runtime.hpp"
#include "aot_blocks.hpp"

#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <limits>
#include <string>
#include <vector>

namespace aot = double_rock::generated::aot;

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "Usage: mm9_qemu_entry_probe <MM9-DOL>\n";
        return 2;
    }

    if (sizeof(void*) != 4) {
        std::cerr << "ERROR: This harness requires a 32-bit process.\n";
        return 1;
    }

    std::ifstream input(argv[1], std::ios::binary);
    if (!input) {
        std::cerr << "Cannot open MM9 DOL: " << argv[1] << '\n';
        return 1;
    }

    const std::vector<std::uint8_t> dol(
        (std::istreambuf_iterator<char>(input)),
        std::istreambuf_iterator<char>());

    if (dol.empty() || input.bad()) {
        std::cerr << "Failed to read MM9 DOL.\n";
        return 1;
    }

    const auto* code_begin = aot::double_rock_aot_code_begin;
    const auto* code_end = aot::double_rock_aot_code_end;
    const std::size_t linked_code_size =
        static_cast<std::size_t>(code_end - code_begin);

    if (linked_code_size < aot::kCodeSize) {
        std::cerr << "Linked AOT code is too small: "
                  << linked_code_size << " < " << aot::kCodeSize << '\n';
        return 1;
    }

    const std::uintptr_t code_address =
        reinterpret_cast<std::uintptr_t>(code_begin);

    if (code_address > std::numeric_limits<std::uint32_t>::max()) {
        std::cerr << "AOT code address exceeds 32-bit target address space.\n";
        return 1;
    }

    double_rock::runtime::NativeRuntimeConfig config{};
    config.precompiled_executable_storage = code_begin;
    config.precompiled_blocks = aot::kBlocks;
    config.precompiled_block_count = aot::kBlockCount;
    config.precompiled_code_used_bytes = aot::kCodeSize;
    config.precompiled_dol_fingerprint = aot::kDolFingerprint;
    config.executable_base = static_cast<std::uint32_t>(code_address);
    config.executable_capacity = linked_code_size;
    config.title_profile =
        double_rock::runtime::NativeTitleProfile::Mm9Wr9e;

    double_rock::runtime::NativeRuntimeSession session;
    std::string error;

    if (!session.Prepare(dol.data(), dol.size(), config, error)) {
        std::cerr << "MM9_PREPARE_FAILED: " << error << '\n';
        return 1;
    }

    std::cout << "MM9_PREPARED\n"
              << "entry_point=0x" << std::hex << session.state().pc << '\n'
              << "aot_code_address=0x" << code_address << std::dec << '\n'
              << "aot_code_bytes=" << linked_code_size << '\n'
              << "aot_blocks=" << aot::kBlockCount << '\n';

    if (!session.Activate(error)) {
        std::cerr << "MM9_ACTIVATE_FAILED: " << error << '\n';
        return 1;
    }

    std::cout << "MM9_ACTIVATED\n"
              << "execution=STARTING_ENTRY_POINT\n" << std::flush;

    constexpr std::uint32_t kDefaultMaxBlocks = 500000;
    constexpr std::uint32_t kProgressInterval = 100000;
    constexpr std::uint32_t kObservedFillLoop = 0x80006560;
    std::uint32_t max_blocks = kDefaultMaxBlocks;
    if (const char* configured = std::getenv("DR_MM9_MAX_BLOCKS")) {
        errno = 0;
        char* end = nullptr;
        const unsigned long parsed = std::strtoul(configured, &end, 10);
        if (errno != 0 || end == configured || *end != '\0' ||
            parsed == 0ul || parsed > 10000000ul) {
            std::cerr << "Invalid DR_MM9_MAX_BLOCKS (expected 1..10000000): "
                      << configured << '\n';
            return 1;
        }
        max_blocks = static_cast<std::uint32_t>(parsed);
    }
    std::uint32_t timebase_poll_count = 0;
    std::uint64_t timebase_poll_start = 0u;
    std::uint64_t timebase_poll_last = 0u;
    std::uint32_t fill_loop_dispatches = 0;
    std::uint32_t fill_loop_entry_r0 = 0;
    std::uint32_t fill_loop_entry_r3 = 0;
    std::uint32_t exi_status_trace_count = 0;
    std::uint32_t exi_decode_trace_count = 0;
    std::uint32_t exi_char_trace_count = 0;
    std::uint32_t exi_char_trace_printed = 0;
    std::uint32_t exi_batch_end_trace_count = 0;
    std::uint32_t exi_text_calls = 0;
    std::uint32_t exi_text_calls_printed = 0;
    std::array<std::uint32_t, 16> recent_pcs{};
    std::size_t recent_pc_count = 0;
    std::size_t recent_pc_cursor = 0;

    // PATCH60: read-only trace of the retail OS scheduler/thread entry points.
    // This records queue arguments and scheduler globals without changing guest state.
    struct SchedulerApiTrace {
        const char* name;
        std::uint32_t pc;
        std::uint32_t count;
    };
    std::array<SchedulerApiTrace, 6> scheduler_api_traces{{
        {"OSWaitCond", 0x800F642Cu, 0u},
        {"OSInitThreadQueue", 0x800F7B88u, 0u},
        {"SelectThread", 0x800F7EF0u, 0u},
        {"__OSReschedule", 0x800F8118u, 0u},
        {"OSSleepThread", 0x800F8BC4u, 0u},
        {"OSWakeupThread", 0x800F8CB0u, 0u},
    }};

    // PATCH61: read-only trace of the retail Wii IOS IPC client and interrupt path.
    // The 0xCD000000 window is register backing only in this runtime; observing
    // these values helps distinguish an unissued request from a missing reply/IRQ.
    struct IpcApiTrace {
        const char* name;
        std::uint32_t pc;
        std::uint32_t count;
    };
    std::array<IpcApiTrace, 7> ipc_api_traces{{
        {"IPCInit", 0x80118280u, 0u},
        {"IPCReadReg", 0x80118314u, 0u},
        {"IPCWriteReg", 0x80118324u, 0u},
        {"IPCInterruptHandler", 0x801185D0u, 0u},
        {"IPCCltInit", 0x8011877Cu, 0u},
        {"__ios_Ipc2", 0x801188A4u, 0u},
        {"IOS_OpenAsync", 0x80118AE4u, 0u},
    }};

    std::cout << "block_budget=" << max_blocks << '\n' << std::flush;
    for (std::uint32_t step = 0; step < max_blocks; ++step) {
        const std::uint32_t pc_before = session.state().pc;

        for (auto& trace : scheduler_api_traces) {
            if (pc_before != trace.pc)
                continue;
            ++trace.count;
            if (trace.count > 24u)
                continue;

            const auto& trace_state = session.state();
            std::uint32_t reschedule = 0u;
            std::uint32_t run_queue_hint = 0u;
            std::uint32_t run_queue_bits = 0u;
            std::uint32_t current_context = 0u;
            std::uint32_t default_queue = 0u;
            std::uint16_t default_state = 0u;
            const bool reschedule_ok =
                session.memory().Read32(0x804EEA80u, reschedule);
            const bool run_queue_hint_ok =
                session.memory().Read32(0x804EEA84u, run_queue_hint);
            const bool run_queue_bits_ok =
                session.memory().Read32(0x804EEA88u, run_queue_bits);
            const bool current_context_ok =
                session.memory().Read32(0x800000E4u, current_context);
            const bool default_state_ok =
                session.memory().Read16(0x8043D9E0u, default_state);
            const bool default_queue_ok =
                session.memory().Read32(0x8043D9F4u, default_queue);

            std::cout << "MM9_THREAD_API_TRACE name=" << trace.name
                      << " hit=" << std::dec << trace.count
                      << " step=" << step
                      << " pc=0x" << std::hex << pc_before
                      << " r3=0x" << trace_state.gpr[3]
                      << " r4=0x" << trace_state.gpr[4]
                      << " lr=0x" << trace_state.lr
                      << " sp=0x" << trace_state.gpr[1]
                      << " reschedule=0x" << reschedule
                      << " run_queue_hint=0x" << run_queue_hint
                      << " run_queue_bits=0x" << run_queue_bits
                      << " current_context=0x" << current_context
                      << " default_state=0x" << default_state
                      << " default_queue=0x" << default_queue
                      << std::dec
                      << " readable=" << (reschedule_ok && run_queue_hint_ok &&
                          run_queue_bits_ok && current_context_ok &&
                          default_state_ok && default_queue_ok ? 1 : 0)
                      << '\n' << std::flush;
        }

        for (auto& trace : ipc_api_traces) {
            if (pc_before != trace.pc)
                continue;
            ++trace.count;
            if (trace.count > 32u)
                continue;

            const auto& trace_state = session.state();
            std::uint32_t ipc_reg0 = 0u;
            std::uint32_t ipc_reg1 = 0u;
            std::uint32_t ipc_reg2 = 0u;
            std::uint32_t ipc_reg3 = 0u;
            std::uint32_t ppc_irqflag = 0u;
            std::uint32_t ppc_irqmask = 0u;
            std::uint32_t mi_int_cause = 0u;
            std::uint32_t mi_int_mask = 0u;
            const bool reg0_ok = session.memory().Read32(0xCD000000u, ipc_reg0);
            const bool reg1_ok = session.memory().Read32(0xCD000004u, ipc_reg1);
            const bool reg2_ok = session.memory().Read32(0xCD000008u, ipc_reg2);
            const bool reg3_ok = session.memory().Read32(0xCD00000Cu, ipc_reg3);
            const bool irqflag_ok = session.memory().Read32(0xCD000030u, ppc_irqflag);
            const bool irqmask_ok = session.memory().Read32(0xCD000034u, ppc_irqmask);
            const bool mi_cause_ok = session.memory().Read32(0xCC004000u, mi_int_cause);
            const bool mi_mask_ok = session.memory().Read32(0xCC00401Cu, mi_int_mask);

            std::cout << "MM9_IOS_IPC_TRACE name=" << trace.name
                      << " hit=" << std::dec << trace.count
                      << " step=" << step
                      << " pc=0x" << std::hex << pc_before
                      << " r3=0x" << trace_state.gpr[3]
                      << " r4=0x" << trace_state.gpr[4]
                      << " r5=0x" << trace_state.gpr[5]
                      << " r6=0x" << trace_state.gpr[6]
                      << " r7=0x" << trace_state.gpr[7]
                      << " lr=0x" << trace_state.lr
                      << " sp=0x" << trace_state.gpr[1]
                      << " ipc_reg0=0x" << ipc_reg0
                      << " ipc_reg1=0x" << ipc_reg1
                      << " ipc_reg2=0x" << ipc_reg2
                      << " ipc_reg3=0x" << ipc_reg3
                      << " ppc_irqflag=0x" << ppc_irqflag
                      << " ppc_irqmask=0x" << ppc_irqmask
                      << " mi_int_cause=0x" << mi_int_cause
                      << " mi_int_mask=0x" << mi_int_mask
                      << std::dec
                      << " readable=" << (reg0_ok && reg1_ok && reg2_ok && reg3_ok &&
                          irqflag_ok && irqmask_ok && mi_cause_ok && mi_mask_ok ? 1 : 0)
                      << '\n' << std::flush;
        }

        if (pc_before == 0x800F0070u) {
            const auto& clock_state = session.state();
            if (timebase_poll_count == 0u)
                timebase_poll_start = clock_state.timebase;
            timebase_poll_last = clock_state.timebase;
            ++timebase_poll_count;
            if (timebase_poll_count <= 8u ||
                (timebase_poll_count % 100000u) == 0u) {
                std::uint32_t clock_word = 0u;
                const bool clock_word_valid =
                    session.memory().Read32(0x800000F8u, clock_word);
                std::cout << "MM9_TIMEBASE_POLL index=" << std::dec
                          << timebase_poll_count
                          << " tb=0x" << std::hex << clock_state.timebase
                          << " tb_delta=0x" << (clock_state.timebase - timebase_poll_start)
                          << " start_tb=0x" << timebase_poll_start
                          << " elapsed_r3=0x" << clock_state.gpr[3]
                          << " start_r28=0x" << clock_state.gpr[28]
                          << " converted_r0=0x" << clock_state.gpr[0]
                          << " clock_word_valid=" << std::dec << (clock_word_valid ? 1 : 0)
                          << " clock_word_0x800000f8=0x" << std::hex << clock_word
                          << " r30=0x" << clock_state.gpr[30]
                          << '\n' << std::flush;
            }
        }
        recent_pcs[recent_pc_cursor] = pc_before;
        recent_pc_cursor = (recent_pc_cursor + 1u) % recent_pcs.size();
        if (recent_pc_count < recent_pcs.size()) ++recent_pc_count;
        if (pc_before == kObservedFillLoop) {
            if (fill_loop_dispatches == 0) {
                fill_loop_entry_r0 = session.state().gpr[0];
                fill_loop_entry_r3 = session.state().gpr[3];
            }
            ++fill_loop_dispatches;
        }

        // DOL disassembly identifies 0x80116854 as a routine that receives
        // a guest buffer in r3 and a byte count in r4, then uses EXI CS1.
        // Capture its text payload before executing it; never modify guest state.
        if (pc_before == 0x80116854u) {
            const auto& text_state = session.state();
            ++exi_text_calls;
            if (exi_text_calls_printed < 32u) {
                const std::uint32_t guest_ptr = text_state.gpr[3];
                const std::uint32_t guest_length = text_state.gpr[4];
                const std::uint32_t capture_length =
                    guest_length < 192u ? guest_length : 192u;
                std::string captured;
                captured.reserve(capture_length);
                bool readable = true;
                for (std::uint32_t i = 0; i < capture_length; ++i) {
                    const std::uint64_t address =
                        static_cast<std::uint64_t>(guest_ptr) + i;
                    std::uint8_t byte = 0u;
                    if (address > 0xFFFFFFFFull ||
                        !session.memory().Read8(static_cast<std::uint32_t>(address), byte)) {
                        readable = false;
                        break;
                    }
                    captured.push_back(static_cast<char>(byte));
                }

                std::cout << "MM9_EXI_TEXT_CALL index=" << std::dec << exi_text_calls
                          << " guest_ptr=0x" << std::hex << guest_ptr
                          << " length=0x" << guest_length
                          << " lr=0x" << text_state.lr
                          << " captured=" << std::dec << captured.size()
                          << " readable=" << (readable ? 1 : 0)
                          << " text=\"";
                for (unsigned char ch : captured) {
                    if (ch == '\n') std::cout << "\\n";
                    else if (ch == '\r') std::cout << "\\r";
                    else if (ch == '\t') std::cout << "\\t";
                    else if (ch == '\\' || ch == '"') {
                        std::cout << '\\' << static_cast<char>(ch);
                    } else if (ch >= 0x20u && ch <= 0x7Eu) {
                        std::cout << static_cast<char>(ch);
                    } else {
                        std::cout << '.';
                    }
                }
                std::cout << "\"";
                if (guest_length > capture_length) std::cout << " truncated=1";
                std::cout << '\n' << std::flush;
                ++exi_text_calls_printed;
            }
        }

        // The retail MM9 routine at 0x80116854 prints the RVL_SDK banner
        // through EXI. Its byte-send loop begins at 0x80116A04. Capture the
        // character about to be sent and the buffer cursors so we can tell
        // whether startup is merely spending its block budget in OSReport.
        if (pc_before == 0x8011692Cu && exi_status_trace_count < 16u) {
            const auto& s = session.state();
            std::uint32_t data = 0u, csr = 0u, cr = 0u;
            session.memory().Read32(0xCD006810u, data);
            session.memory().Read32(0xCD006800u, csr);
            session.memory().Read32(0xCD00680Cu, cr);
            std::cout << "MM9_EXI_STATUS_TRACE index=" << std::dec
                      << (exi_status_trace_count + 1u)
                      << " text_ptr=0x" << std::hex << s.gpr[30]
                      << " text_remaining=" << std::dec << s.gpr[31]
                      << " batch_remaining=" << s.gpr[27]
                      << " saved_status=0x" << std::hex << s.gpr[0]
                      << " exi_csr=0x" << csr
                      << " exi_cr=0x" << cr
                      << " exi_data=0x" << data << '\n' << std::flush;
            ++exi_status_trace_count;
        }

        if (pc_before == 0x80116A04u) {
            const auto& s = session.state();
            ++exi_char_trace_count;
            if (exi_char_trace_printed < 96u) {
                std::uint8_t ch = 0u;
                const bool readable = session.memory().Read8(s.gpr[30], ch);
                std::uint32_t data = 0u, csr = 0u, cr = 0u;
                session.memory().Read32(0xCD006810u, data);
                session.memory().Read32(0xCD006800u, csr);
                session.memory().Read32(0xCD00680Cu, cr);
                std::cout << "MM9_EXI_CHAR_TRACE index=" << std::dec
                          << exi_char_trace_count
                          << " ptr=0x" << std::hex << s.gpr[30]
                          << " byte=0x" << static_cast<unsigned>(ch)
                          << " readable=" << std::dec << (readable ? 1 : 0)
                          << " remaining=" << s.gpr[31]
                          << " batch_remaining=" << s.gpr[27]
                          << " exi_csr=0x" << std::hex << csr
                          << " exi_cr=0x" << cr
                          << " exi_data=0x" << data
                          << " char=";
                if (!readable) std::cout << "<unreadable>";
                else if (ch == '\n') std::cout << "<LF>";
                else if (ch == '\r') std::cout << "<CR>";
                else if (ch == '\t') std::cout << "<TAB>";
                else if (ch >= 0x20u && ch <= 0x7Eu)
                    std::cout << '\'' << static_cast<char>(ch) << '\'';
                else std::cout << "<nonprintable>";
                std::cout << '\n' << std::flush;
                ++exi_char_trace_printed;
            }
        }

        if (pc_before == 0x80116A54u && exi_batch_end_trace_count < 16u) {
            const auto& s = session.state();
            std::cout << "MM9_EXI_BATCH_END index=" << std::dec
                      << (exi_batch_end_trace_count + 1u)
                      << " text_remaining=" << s.gpr[31]
                      << " text_ptr=0x" << std::hex << s.gpr[30]
                      << " batch_remaining=" << std::dec << s.gpr[27]
                      << "\n" << std::flush;
            ++exi_batch_end_trace_count;
        }

        // Trace the retail status-result decode. The DOL does:
        // lwz r0,12(r1); rlwinm r0,r0,8,26,31; subfic r27,r0,32;
        // cmpwi r27,0; cmpwi r27,32. Capture each step, plus the raw
        // EXI DATA register and the word EXIImm placed at stack+12.
        if ((pc_before == 0x8011699Cu || pc_before == 0x801169A0u ||
             pc_before == 0x801169A4u || pc_before == 0x801169A8u ||
             pc_before == 0x801169B8u || pc_before == 0x801169BCu ||
             pc_before == 0x801169C0u) && exi_decode_trace_count < 84u) {
            const auto& s = session.state();
            std::uint32_t stack_word = 0u, data = 0u, csr = 0u, cr = 0u;
            const bool stack_valid =
                session.memory().Read32(s.gpr[1] + 12u, stack_word);
            session.memory().Read32(0xCD006810u, data);
            session.memory().Read32(0xCD006800u, csr);
            session.memory().Read32(0xCD00680Cu, cr);
            std::cout << "MM9_EXI_DECODE_TRACE index=" << std::dec
                      << (exi_decode_trace_count + 1u)
                      << " pc=0x" << std::hex << pc_before
                      << " r0=0x" << s.gpr[0]
                      << " r27=0x" << s.gpr[27]
                      << " r30=0x" << s.gpr[30]
                      << " r31=0x" << s.gpr[31]
                      << " sp=0x" << s.gpr[1]
                      << " stack12=0x" << stack_word
                      << " stack_valid=" << std::dec << (stack_valid ? 1 : 0)
                      << " exi_data=0x" << std::hex << data
                      << " exi_csr=0x" << csr
                      << " exi_cr=0x" << cr
                      << " cr_field=0x" << s.cr
                      << '\n' << std::flush;
            ++exi_decode_trace_count;
        }

        double_rock::ppc::DispatchStatus dispatch{};
        const auto result = session.RunOneBlock(dispatch, error);

        if (result != double_rock::runtime::NativeRuntimeStepStatus::Executed &&
            result != double_rock::runtime::NativeRuntimeStepStatus::GuestHookExecuted) {
            const auto& state = session.state();

            std::uint32_t fault_instruction = 0u;
            const bool has_fault_instruction =
                session.memory().Read32(state.pc, fault_instruction);

            std::cout << "MM9_GUEST_STOP\n"
                      << "step=" << std::dec << step << '\n'
                      << "guest_pc_before=0x" << std::hex << pc_before << '\n'
                      << "guest_pc_after=0x" << state.pc << '\n'
                      << "dispatch="
                      << double_rock::ppc::DispatchStatusName(dispatch) << '\n'
                      << "memory_fault=0x" << state.memory_fault << '\n'
                      << "memory_fault_address=0x" << state.memory_fault_address << '\n'
                      << "fault_instruction_present=" << std::dec
                      << (has_fault_instruction ? 1 : 0) << '\n'
                      << "fault_instruction=0x" << std::hex
                      << fault_instruction << '\n'
                      << "exception_pending=0x" << state.exception_pending << '\n'
                      << "exception_fault=0x" << state.exception_fault << '\n'
                      << "r0=0x" << state.gpr[0]
                      << " r1=0x" << state.gpr[1]
                      << " r3=0x" << state.gpr[3]
                      << " r4=0x" << state.gpr[4]
                      << " r5=0x" << state.gpr[5] << '\n'
                      << "lr=0x" << state.lr
                      << " ctr=0x" << state.ctr
                      << " cr=0x" << state.cr << std::dec << '\n'
                      << "error=" << error << '\n'
                      << "timebase=0x" << std::hex << state.timebase << std::dec << '\n'
                      << "timebase_poll_count=" << timebase_poll_count << '\n';
        
    // PATCH51 diagnostic: inspect the caller inside __AIClockInit.
    std::cout << "MM9_AI_CLOCK_CALLER_WORDS" << '\n';
    for (unsigned i = 0; i < 16; ++i) {
        const std::uint32_t address = 0x800F01D8u + i * 4u;
        std::uint32_t instruction = 0u;
        const bool readable =
            session.memory().Read32(address, instruction);
        std::cout << "ai_clock_instruction address=0x" << std::hex
                  << address << " word=0x" << instruction
                  << " readable=" << std::dec << (readable ? 1 : 0)
                  << '\n';
    }

    std::cout << "recent_guest_pcs=";
            const std::size_t first =
                (recent_pc_cursor + recent_pcs.size() - recent_pc_count) %
                recent_pcs.size();
            for (std::size_t i = 0; i < recent_pc_count; ++i) {
                if (i != 0) std::cout << ',';
                std::cout << "0x" << std::hex
                          << recent_pcs[(first + i) % recent_pcs.size()];
            }
            std::cout << std::dec << '\n';
                        // PATCH52: inspect arena globals using the actual getter lwz instructions.
            std::cout << "MM9_STOP_GPRS_AND_ARENAS\n";
            for (unsigned patch52_i = 0; patch52_i < 32; ++patch52_i) {
                std::cout << " r" << std::dec << patch52_i << "=0x"
                          << std::hex << state.gpr[patch52_i];
            }
            std::cout << std::dec << '\n';

            struct Patch52ArenaGetter {
                const char* name;
                std::uint32_t pc;
            };
            const Patch52ArenaGetter patch52_getters[] = {
                {"MEM1ArenaHi", 0x800EFF7Cu},
                {"MEM2ArenaHi", 0x800EFF84u},
                {"MEM1ArenaLo", 0x800EFF94u},
                {"MEM2ArenaLo", 0x800EFF9Cu}
            };

            for (const auto& patch52_getter : patch52_getters) {
                std::uint32_t patch52_ins = 0u;
                std::uint32_t patch52_ret = 0u;
                std::uint32_t patch52_value = 0u;
                const bool patch52_ins_ok =
                    session.memory().Read32(patch52_getter.pc, patch52_ins);
                const bool patch52_ret_ok =
                    session.memory().Read32(patch52_getter.pc + 4u, patch52_ret);
                const bool patch52_is_lwz_r3_r13 =
                    patch52_ins_ok &&
                    (patch52_ins >> 26) == 32u &&
                    ((patch52_ins >> 21) & 31u) == 3u &&
                    ((patch52_ins >> 16) & 31u) == 13u;
                const std::int32_t patch52_disp =
                    static_cast<std::int16_t>(patch52_ins & 0xFFFFu);
                const std::uint32_t patch52_addr =
                    state.gpr[13] + static_cast<std::uint32_t>(patch52_disp);
                const bool patch52_getter_valid =
                    patch52_is_lwz_r3_r13 && patch52_ret_ok &&
                    patch52_ret == 0x4E800020u;
                const bool patch52_value_ok =
                    patch52_getter_valid &&
                    session.memory().Read32(patch52_addr, patch52_value);

                std::cout << "arena_getter name=" << patch52_getter.name
                          << " instruction=0x" << std::hex << patch52_ins
                          << " return=0x" << patch52_ret
                          << " lwz_r3_r13=" << std::dec
                          << (patch52_is_lwz_r3_r13 ? 1 : 0)
                          << " global_address=0x" << std::hex << patch52_addr
                          << " value=0x" << patch52_value
                          << " valid=" << std::dec
                          << (patch52_value_ok ? 1 : 0) << '\n';
            }

            // Dump loader hand-off words for inspection only; do not seed them.
            for (std::uint32_t patch52_addr = 0x80003100u;
                 patch52_addr < 0x80003140u; patch52_addr += 4u) {
                std::uint32_t patch52_value = 0u;
                const bool patch52_ok =
                    session.memory().Read32(patch52_addr, patch52_value);
                std::cout << "lowmem address=0x" << std::hex << patch52_addr
                          << " value=0x" << patch52_value
                          << " readable=" << std::dec
                          << (patch52_ok ? 1 : 0) << '\n';
            }

return 2;
        }

        if (step == 0) {
            std::cout << "MM9_ENTRY_BLOCK_EXECUTED\n"
                      << "next_guest_pc=0x" << std::hex
                      << session.state().pc << std::dec << '\n'
                      << std::flush;
        }
        if ((step + 1u) % kProgressInterval == 0u) {
            const auto& progress = session.state();
            std::cout << "MM9_PROGRESS\n"
                      << "blocks_executed=" << std::dec << (step + 1u) << '\n'
                      << "guest_pc=0x" << std::hex << progress.pc
                      << " r0=0x" << progress.gpr[0]
                      << " r3=0x" << progress.gpr[3]
                      << " r4=0x" << progress.gpr[4]
                      << " lr=0x" << progress.lr << std::dec << '\n'
                      << std::flush;
        }
    }

    const auto& final_state = session.state();
    std::cout << "MM9_THREAD_API_CALL_COUNTS\n";
    for (const auto& trace : scheduler_api_traces) {
        std::cout << "MM9_THREAD_API_CALL_COUNT name=" << trace.name
                  << " count=" << trace.count << '\n';
    }
    std::cout << "MM9_IOS_IPC_CALL_COUNTS\n";
    for (const auto& trace : ipc_api_traces) {
        std::cout << "MM9_IOS_IPC_CALL_COUNT name=" << trace.name
                  << " count=" << trace.count << '\n';
    }
    std::cout << "MM9_EXI_TEXT_CALL_COUNT=" << exi_text_calls << '\n';
    std::cout << "MM9_EXI_CHAR_TRACE_COUNT=" << exi_char_trace_count << '\n';
    std::cout << "MM9_EXI_DECODE_TRACE_COUNT=" << exi_decode_trace_count << '\n';
    std::cout << "MM9_EXI_STATUS_TRACE_COUNT=" << exi_status_trace_count << '\n';
    std::cout << "MM9_EXI_BATCH_END_COUNT=" << exi_batch_end_trace_count << '\n';
    std::cout << "MM9_BLOCK_BUDGET_REACHED\n"
              << "blocks_executed=" << max_blocks << '\n'
              << "timebase_final=0x" << std::hex << final_state.timebase << '\n'
              << "timebase_poll_count=" << std::dec << timebase_poll_count << '\n'
              << "idle_skip_ticks_total=" << session.idle_skip_ticks_total() << '\n'
              << "timebase_poll_start=0x" << std::hex << timebase_poll_start
              << " timebase_poll_last=0x" << timebase_poll_last << '\n'
              << "guest_pc=0x" << std::hex << final_state.pc << '\n'
              << "fill_loop_dispatches=" << std::dec << fill_loop_dispatches << '\n'
              << "fill_loop_entry_r0=0x" << std::hex << fill_loop_entry_r0
              << " fill_loop_current_r0=0x" << final_state.gpr[0]
              << " fill_loop_r0_decrement=0x"
              << (fill_loop_entry_r0 - final_state.gpr[0]) << '\n'
              << "fill_loop_entry_r3=0x" << fill_loop_entry_r3
              << " fill_loop_current_r3=0x" << final_state.gpr[3] << '\n'
              << "r7=0x" << final_state.gpr[7] << '\n'
              << "cr=0x" << final_state.cr
              << " lr=0x" << final_state.lr
              << " ctr=0x" << final_state.ctr << '\n'
              << "memory_fault=0x" << final_state.memory_fault
              << " exception_pending=0x" << final_state.exception_pending
              << " exception_fault=0x" << final_state.exception_fault
              << std::dec << '\n';

    // PATCH49: capture complete guest state at block-budget exhaustion.
    std::cout << "MM9_PATCH49_FINAL_STATE" << '\n';
    std::cout << "final_pc=0x" << std::hex << final_state.pc << '\n';

    std::cout << "MM9_FINAL_GPR";
    for (unsigned i = 0; i < 32; ++i) {
        std::cout << " r" << std::dec << i << "=0x"
                  << std::hex << final_state.gpr[i];
    }
    std::cout << std::dec << '\n';

    std::cout << "MM9_FINAL_PC_WORDS" << '\n';
    const std::uint32_t code_base =
        (final_state.pc & ~std::uint32_t{3}) - 16u;

    for (unsigned i = 0; i < 9; ++i) {
        const std::uint32_t address = code_base + i * 4u;
        std::uint32_t instruction = 0u;
        const bool readable =
            session.memory().Read32(address, instruction);

        std::cout << "guest_instruction address=0x" << std::hex
                  << address << " word=0x" << instruction
                  << " readable=" << std::dec << (readable ? 1 : 0)
                  << '\n';
    }

    std::cout << "recent_guest_pcs=";
    const std::size_t first =
        (recent_pc_cursor + recent_pcs.size() - recent_pc_count) %
        recent_pcs.size();
    for (std::size_t i = 0; i < recent_pc_count; ++i) {
        if (i != 0) std::cout << ',';
        std::cout << "0x" << std::hex
                  << recent_pcs[(first + i) % recent_pcs.size()];
    }
    std::cout << std::dec << '\n';

    std::uint32_t exi_value = 0u;
    for (const std::uint32_t address : {
             0xCD006800u, 0xCD00680Cu, 0xCD006810u,
             0xCD006814u, 0xCD006820u, 0xCD006824u,
             0xCD006828u, 0xCD006834u, 0xCD006838u}) {
        if (session.memory().Read32(address, exi_value))
            std::cout << "EXI_REGISTER address=0x" << std::hex << address
                      << " value=0x" << exi_value << std::dec << '\n';
    }

    std::array<double_rock::runtime::ExiMmioWrite, 32> exi_writes{};
    const std::size_t exi_write_count = session.memory().CopyRecentExiWrites(
        exi_writes.data(), exi_writes.size());
    std::cout << "recent_exi_writes=" << std::dec << exi_write_count << '\n';
    for (std::size_t i = 0; i < exi_write_count; ++i) {
        std::cout << "EXI_WRITE address=0x" << std::hex
                  << exi_writes[i].address << " value=0x"
                  << exi_writes[i].value << std::dec << '\n';
    }

    std::array<double_rock::runtime::ExiMmioAccess, 128> exi_accesses{};
    const std::size_t exi_access_count = session.memory().CopyRecentExiAccesses(
        exi_accesses.data(), exi_accesses.size());
    std::cout << "recent_exi_accesses=" << std::dec << exi_access_count << '\n';
    for (std::size_t i = 0; i < exi_access_count; ++i) {
        const auto& event = exi_accesses[i];
        std::cout << "EXI_ACCESS pc=0x" << std::hex << event.guest_pc
                  << " op=" << (event.write ? 'W' : 'R')
                  << " address=0x" << event.address
                  << " value=0x" << event.value
                  << " csr=0x" << event.csr
                  << " cr=0x" << event.cr
                  << " data=0x" << event.data
                  << " lr=0x" << event.lr
                  << " r0=0x" << event.gpr[0]
                  << " r1=0x" << event.gpr[1]
                  << " r2=0x" << event.gpr[2]
                  << " r3=0x" << event.gpr[3]
                  << " r4=0x" << event.gpr[4]
                  << " r5=0x" << event.gpr[5]
                  << " r6=0x" << event.gpr[6]
                  << " r7=0x" << event.gpr[7]
                  << " r27=0x" << event.gpr[27]
                  << " r28=0x" << event.gpr[28]
                  << " r29=0x" << event.gpr[29]
                  << " r30=0x" << event.gpr[30]
                  << " r31=0x" << event.gpr[31]
                  << " buffer=0x" << event.buffer_address
                  << " buffer_word=0x" << event.buffer_word
                  << " buffer_valid=" << std::dec << (event.buffer_word_valid ? 1 : 0)
                  << " stack=0x" << std::hex << event.stack_address
                  << " stack0=0x" << event.stack_word0
                  << " stack1=0x" << event.stack_word1
                  << " stack_valid=" << std::dec << (event.stack_words_valid ? 1 : 0)
                  << '\n';
    }

    // PATCH57: read-only scheduler and interrupt diagnostics. Do not change
    // guest state: these values distinguish an empty run queue from a missed
    // interrupt or a scheduler queue/bitmask inconsistency.
    {
        const auto dump32 = [&](const char* name, std::uint32_t address) {
            std::uint32_t value = 0u;
            const bool valid = session.memory().Read32(address, value);
            std::cout << "MM9_SCHED32 name=" << name << " address=0x"
                      << std::hex << address << " value=0x" << value
                      << std::dec << " readable=" << (valid ? 1 : 0) << '\n';
        };
        const auto dump16 = [&](const char* name, std::uint32_t address) {
            std::uint16_t value = 0u;
            const bool valid = session.memory().Read16(address, value);
            std::cout << "MM9_SCHED16 name=" << name << " address=0x"
                      << std::hex << address << " value=0x" << value
                      << std::dec << " readable=" << (valid ? 1 : 0) << '\n';
        };

        std::cout << "MM9_PATCH57_SCHEDULER_DIAGNOSTICS\n";
        // SDK symbols from this MM9 WR9E DOL.
        dump32("Reschedule", 0x804EEA80u);
        dump32("RunQueueHint", 0x804EEA84u);
        dump32("RunQueueBits", 0x804EEA88u);
        dump32("CurrentContext_lowmem", 0x800000E4u);
        dump32("SwitchThreadCallback", 0x804ED488u);
        dump32("LastInterruptSrr0", 0x804EEA50u);
        dump16("LastInterrupt", 0x804EEA54u);
        dump32("LastInterruptTime_hi", 0x804EEA58u);
        dump32("LastInterruptTime_lo", 0x804EEA5Cu);
        dump32("InterruptHandlerTable", 0x804EEA60u);
        dump32("ExpireSetExpiredFlag", 0x804EEAE4u);
        dump32("ExpireThread", 0x804EEAE8u);
        dump32("ExpireTime_hi", 0x804EEAF0u);
        dump32("ExpireTime_lo", 0x804EEAF4u);
        dump32("DVDThreadQueue_head", 0x804EEB08u);
        dump32("DVDThreadQueue_tail", 0x804EEB0Cu);

        // DefaultThread object and its standard OSThread fields.
        constexpr std::uint32_t kDefaultThread = 0x8043D718u;
        dump16("DefaultThread_state", kDefaultThread + 0x2C8u);
        dump16("DefaultThread_flags", kDefaultThread + 0x2CAu);
        dump32("DefaultThread_suspend", kDefaultThread + 0x2CCu);
        dump32("DefaultThread_priority", kDefaultThread + 0x2D0u);
        dump32("DefaultThread_queue", kDefaultThread + 0x2DCu);
        // PATCH58: inspect the queue object on which DefaultThread is waiting.
        // The pointer is guest data; this diagnostic does not mutate it.
        {
            std::uint32_t waitQueueAddress = 0u;
            const bool waitQueueValid = session.memory().Read32(
                kDefaultThread + 0x2DCu, waitQueueAddress);
            std::cout << "MM9_PATCH58_DEFAULT_WAIT_QUEUE pointer=0x"
                      << std::hex << waitQueueAddress << std::dec
                      << " readable=" << (waitQueueValid ? 1 : 0) << '\n';
            if (waitQueueValid && waitQueueAddress != 0u) {
                // Include a few words before the pointer as well as the first
                // words of the queue object, to expose nearby allocator/header
                // information without assuming a particular queue layout.
                for (std::int32_t offset = -16; offset < 48; offset += 4) {
                    const std::uint32_t address = waitQueueAddress +
                        static_cast<std::uint32_t>(offset);
                    std::uint32_t value = 0u;
                    const bool valid = session.memory().Read32(address, value);
                    std::cout << "MM9_WAITQ_WORD offset=";
                    if (offset < 0)
                        std::cout << "-0x" << std::hex << -offset;
                    else
                        std::cout << "0x" << std::hex << offset;
                    std::cout << " address=0x" << address
                              << " value=0x" << value << std::dec
                              << " readable=" << (valid ? 1 : 0) << '\n';
                }
            }
        }
        dump32("DefaultThread_next", kDefaultThread + 0x2E0u);
        dump32("DefaultThread_prev", kDefaultThread + 0x2E4u);

        // SelectThread uses 32 head/tail pairs beginning at 0x8043DB30.
        constexpr std::uint32_t kRunQueueBase = 0x8043DB30u;
        for (std::uint32_t priority = 0u; priority < 32u; ++priority) {
            std::uint32_t head = 0u;
            std::uint32_t tail = 0u;
            const std::uint32_t entry = kRunQueueBase + priority * 8u;
            const bool headValid = session.memory().Read32(entry, head);
            const bool tailValid = session.memory().Read32(entry + 4u, tail);
            if (!headValid || !tailValid || head != 0u || tail != 0u) {
                std::cout << "MM9_RUNQUEUE priority=" << std::dec << priority
                          << " head=0x" << std::hex << head
                          << " tail=0x" << tail
                          << std::dec << " readable="
                          << ((headValid && tailValid) ? 1 : 0) << '\n';
            }
        }

        // Hardware interrupt state: report only; do not synthesize interrupts.
        dump32("PI_INT_CAUSE", 0xCC003000u);
        dump32("PI_INT_MASK", 0xCC003004u);
        dump32("MI_INT_CAUSE", 0xCC004000u);
        dump32("MI_INT_MASK", 0xCC00401Cu);
        dump16("DSP_CONTROL_STATUS", 0xCC00500Au);
        dump32("PPC_IRQFLAG", 0xCD000030u);
        dump32("PPC_IRQMASK", 0xCD000034u);
        dump32("EXI0_CSR", 0xCD006800u);
        dump32("EXI0_CR", 0xCD00680Cu);
        dump32("EXI0_DATA", 0xCD006810u);
        std::cout << std::flush;
    }
    return 3;
}

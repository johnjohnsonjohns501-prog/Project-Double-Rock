#include "double_rock/ppc_memory_bridge.hpp"

#include <cstdint>
#include <cstdio>
#include <string>

namespace {
int failures = 0;
void Check(bool condition, const char* label)
{
    std::printf("[%s] %s\n", condition ? "PASS" : "FAIL", label);
    if (!condition) ++failures;
}
}

int main()
{
    using namespace double_rock;
    runtime::GuestMemory memory;
    std::string error;
    Check(memory.MapRegion(0x80001000u, 16, runtime::RegionKind::Data, error),
          "creates a guest region for the PPC memory bridge");

    Check(runtime::WritePPCGuestWord(memory, 0x80001000u, 0x12345678u),
          "PPC bridge writes a big-endian guest word");
    std::uint32_t value = 0;
    Check(runtime::ReadPPCGuestWord(memory, 0x80001000u, value) && value == 0x12345678u,
          "PPC bridge reads back the exact guest word");
    Check(!runtime::ReadPPCGuestWord(memory, 0x80002000u, value),
          "PPC bridge rejects unmapped reads");
    Check(!runtime::WritePPCGuestWord(memory, 0x80002000u, 0xAABBCCDDu),
          "PPC bridge rejects unmapped writes");
    Check(runtime::WritePPCGuestByte(memory, 0x80001004u, 0x1ABu) &&
          runtime::ReadPPCGuestByte(memory, 0x80001004u, value) && value == 0xABu,
          "PPC bridge stores and zero-extends big-endian bytes");
    Check(runtime::WritePPCGuestHalfword(memory, 0x80001006u, 0x12345u) &&
          runtime::ReadPPCGuestHalfword(memory, 0x80001006u, value) && value == 0x2345u,
          "PPC bridge stores and zero-extends big-endian halfwords");
    Check(!runtime::ReadPPCGuestByte(memory, 0x80002000u, value) &&
          !runtime::ReadPPCGuestHalfword(memory, 0x80002000u, value),
          "PPC bridge rejects unmapped byte and halfword reads");
    Check(!runtime::WritePPCGuestByte(memory, 0x80002000u, 0xAAu) &&
          !runtime::WritePPCGuestHalfword(memory, 0x80002000u, 0xBEEFu),
          "PPC bridge rejects unmapped byte and halfword writes");

    std::uint64_t fp_bits = 0;
    Check(memory.Write32(0x80001008u, 0x3FC00000u) &&
          runtime::LoadPPCFloat32(memory, 0x80001008u, fp_bits) &&
          fp_bits == 0x3FF8000000000000ull,
          "lfs widens an IEEE-754 binary32 value into the PPC binary64 FPR representation");
    Check(runtime::StorePPCFloat32(memory, 0x80001008u, fp_bits) &&
          memory.Read32(0x80001008u, value) && value == 0x3FC00000u,
          "stfs narrows a PPC FPR value back to big-endian binary32");
    Check(memory.Write64(0x80001000u, 0x400921FB54442D18ull) &&
          runtime::LoadPPCFloat64(memory, 0x80001000u, fp_bits) &&
          fp_bits == 0x400921FB54442D18ull,
          "lfd preserves the exact IEEE-754 binary64 payload");
    Check(runtime::StorePPCFloat64(memory, 0x80001000u, fp_bits) &&
          memory.Read64(0x80001000u, fp_bits) && fp_bits == 0x400921FB54442D18ull,
          "stfd preserves the exact IEEE-754 binary64 payload");
    Check(runtime::StorePPCFloat32(memory, 0x80001008u, 0x3FF199999999999Aull) &&
          memory.Read32(0x80001008u, value) && value == 0x3F8CCCCDu,
          "stfs rounds binary64 FPR data to the nearest binary32 representation");
    fp_bits = 0x1122334455667788ull;
    Check(!runtime::LoadPPCFloat64(memory, 0x80002000u, fp_bits) &&
          fp_bits == 0x1122334455667788ull,
          "failed lfd leaves the destination FPR payload unchanged");
    Check(!runtime::StorePPCFloat64(memory, 0x80002000u, 0xAABBCCDDEEFF0011ull),
          "stfd rejects an unmapped guest destination");

    ppc::PPCState state{};
    state.memory_context = 0x11111111u;
    state.load32_callback = 0x22222222u;
    state.store32_callback = 0x33333333u;
    state.memory_fault = 0x44444444u;
    state.load8_callback = 0x55555555u;
    state.load16_callback = 0x66666666u;
    state.store8_callback = 0x77777777u;
    state.store16_callback = 0x88888888u;
    state.load_f32_to_fpr_callback = 0x99999999u;
    state.load_f64_to_fpr_callback = 0xAAAAAAAAu;
    state.store_f32_from_fpr_callback = 0xBBBBBBBBu;
    state.store_f64_from_fpr_callback = 0xCCCCCCCCu;
    state.dcbz_callback = 0xDDDDDDDDu;
    if (sizeof(void*) == 4) {
        Check(runtime::BindPPCGuestMemory(state, memory, error),
              "binds the GuestMemory callbacks in a 32-bit target process");
        Check(state.memory_context != 0 && state.load32_callback != 0 &&
              state.store32_callback != 0 && state.load8_callback != 0 &&
              state.load16_callback != 0 && state.store8_callback != 0 &&
              state.store16_callback != 0 && state.load_f32_to_fpr_callback != 0 &&
              state.load_f64_to_fpr_callback != 0 && state.store_f32_from_fpr_callback != 0 &&
              state.store_f64_from_fpr_callback != 0 && state.memory_fault == 0,
              "successful callback binding commits the complete width-specific target ABI");
    } else {
        Check(!runtime::BindPPCGuestMemory(state, memory, error) &&
              error.find("32-bit") != std::string::npos,
              "64-bit host refuses unsafe target pointer truncation");
        Check(state.memory_context == 0x11111111u &&
              state.load32_callback == 0x22222222u &&
              state.store32_callback == 0x33333333u &&
              state.memory_fault == 0x44444444u &&
              state.load8_callback == 0x55555555u &&
              state.load16_callback == 0x66666666u &&
              state.store8_callback == 0x77777777u &&
              state.store16_callback == 0x88888888u &&
              state.load_f32_to_fpr_callback == 0x99999999u &&
              state.load_f64_to_fpr_callback == 0xAAAAAAAAu &&
              state.store_f32_from_fpr_callback == 0xBBBBBBBBu &&
              state.store_f64_from_fpr_callback == 0xCCCCCCCCu &&
              state.dcbz_callback == 0xDDDDDDDDu,
              "failed callback binding leaves PPCState untouched, including dcbz callback");
    }

    runtime::ClearPPCMemoryFault(state);
    Check(state.memory_fault == 0 && state.memory_fault_address == 0,
          "runtime can clear memory fault code and diagnostic address before dispatch");

    // Stage 17 dcbz: aligned 32-byte Gekko cache block, with no partial writes on faults.
    {
        runtime::GuestMemory cache_memory;
        std::string cache_error;
        Check(cache_memory.MapRegion(0x80003000u, 64, runtime::RegionKind::Data, cache_error),
              "maps two guest cache blocks for dcbz");
        for (std::uint32_t offset = 0; offset < 64u; ++offset)
            (void)cache_memory.Write8(0x80003000u + offset, static_cast<std::uint8_t>(offset + 1u));
        ppc::PPCState cache_state{};
        Check(runtime::RunPPCDataCacheBlockZero(cache_state, cache_memory, 0x80003017u) == 0u,
              "dcbz succeeds for an address inside a mapped cache block");
        std::uint8_t first = 0xFFu, last = 0xFFu, next = 0;
        Check(cache_memory.Read8(0x80003000u, first) &&
              cache_memory.Read8(0x8000301Fu, last) &&
              cache_memory.Read8(0x80003020u, next) && first == 0u && last == 0u && next == 33u,
              "dcbz zeroes exactly the aligned 32-byte block and preserves the adjacent block");
        Check(runtime::RunPPCDataCacheBlockZero(cache_state, cache_memory, 0x80004000u) != 0u &&
              cache_state.memory_fault != 0u &&
              cache_state.memory_fault_address == 0x80004000u,
              "dcbz on an unmapped block reports its guest effective address");
    }

    // ---- Stage 14: psq_l / psq_st through real GuestMemory
    {
        ppc::PPCState q{};
        q.gqr[1] = (7u << 16) | (8u << 24) | 7u | (8u << 8); // s16, scale 8 for load and store
        std::string qerror;
        runtime::GuestMemory qmem;
        Check(qmem.MapRegion(0x80003000u, 32, runtime::RegionKind::Data, qerror), "maps psq test memory");
        Check(qmem.Write16(0x80003000u, 0x0180u) && qmem.Write16(0x80003002u, 0xFE80u),
              "writes two big-endian s16 elements");
        const std::uint32_t psq_l = (56u << 26) | (3u << 21) | (1u << 16) | (1u << 12); // FRT=3 W=0 I=1
        Check(runtime::RunPPCPairedQuantizedLoad(q, qmem, 0x80003000u, psq_l) == 0 &&
              q.fpr[3] == 0x3FF8000000000000ull && q.ps1[3] == 0xBFF8000000000000ull,
              "psq_l reads 1.5 and -1.5 from s16/scale 8 guest memory");
        const std::uint32_t psq_st = (60u << 26) | (3u << 21) | (1u << 16) | (1u << 12);
        Check(runtime::RunPPCPairedQuantizedStore(q, qmem, 0x80003008u, psq_st) == 0, "psq_st writes through GuestMemory");
        std::uint16_t h0 = 0, h1 = 0;
        Check(qmem.Read16(0x80003008u, h0) && qmem.Read16(0x8000300Au, h1) && h0 == 0x0180u && h1 == 0xFE80u,
              "psq_st round-trips the quantized pair");
        {
            struct Pipe { std::uint8_t bytes[16]; std::size_t count; } pipe{};
            qmem.SetWiiGpFifoWriteSink(&pipe,
                [](void* c, const std::uint8_t* b, std::size_t len) noexcept {
                    auto* p = static_cast<Pipe*>(c);
                    for (std::size_t i = 0; i < len && p->count < sizeof(p->bytes); ++i)
                        p->bytes[p->count++] = b[i];
                });
            ppc::PPCState f{};
            f.gqr[0] = 0u; // float, no scale
            f.fpr[3] = 0x3FF8000000000000ull; // 1.5
            f.ps1[3] = 0xBFF8000000000000ull; // -1.5
            const std::uint32_t psq_st_float = (60u << 26) | (3u << 21) | (1u << 16);
            const std::uint8_t expected[8] = {0x3F, 0xC0, 0x00, 0x00, 0xBF, 0xC0, 0x00, 0x00};
            bool bytes_ok = runtime::RunPPCPairedQuantizedStore(f, qmem, 0xCC008000u, psq_st_float) == 0 &&
                            f.memory_fault == 0u && pipe.count == 8u;
            for (std::size_t i = 0; bytes_ok && i < 8u; ++i) bytes_ok = pipe.bytes[i] == expected[i];
            Check(bytes_ok, "psq_st float pair to the GP FIFO is delivered as eight big-endian bytes in order");
            qmem.SetWiiGpFifoWriteSink(nullptr, nullptr);
            ppc::PPCState g{};
            Check(runtime::RunPPCPairedQuantizedStore(g, qmem, 0xCC008000u, psq_st_float) != 0,
                  "psq_st to the GP FIFO still faults when no sink is attached");
        }
        q.memory_fault = 0;
        Check(runtime::RunPPCPairedQuantizedLoad(q, qmem, 0x90000000u, psq_l) ==
                  static_cast<std::uint32_t>(runtime::PPCMemoryFault::UnmappedOrInvalidAccess) &&
              q.memory_fault == 2u && q.memory_fault_address == 0x90000000u,
              "psq_l to unmapped memory records its guest effective address");
        q.memory_fault = 0;
        q.gqr[2] = 2u << 16; // reserved load type
        const std::uint32_t psq_l_bad = (56u << 26) | (3u << 21) | (1u << 16) | (2u << 12);
        Check(runtime::RunPPCPairedQuantizedLoad(q, qmem, 0x80003000u, psq_l_bad) ==
                  static_cast<std::uint32_t>(runtime::PPCMemoryFault::UnsupportedInstruction) &&
              q.memory_fault == 3u, "reserved quantization type reports UnsupportedInstruction");
        ppc::PPCState staged_state{};
        staged_state.psq_load_callback = 0xDEADBEEFu;
        std::string ferror;
        const bool fbound = runtime::BindPPCFloatingRuntime(staged_state, qmem, ferror);
        if (sizeof(void*) == 4) {
            Check(fbound && staged_state.psq_load_callback != 0xDEADBEEFu && staged_state.psq_store_callback != 0u &&
                  staged_state.paired_single_callback != 0u && staged_state.scalar_fp_callback != 0u,
                  "32-bit target binds scalar, paired-single and psq callbacks");
        } else {
            Check(!fbound && !ferror.empty() && staged_state.psq_load_callback == 0xDEADBEEFu &&
                  staged_state.psq_store_callback == 0u && staged_state.paired_single_callback == 0u &&
                  staged_state.scalar_fp_callback == 0u,
                  "64-bit host refuses to bind psq/paired callbacks and leaves state untouched");
        }
    }
    // DR-125: verify whole-object write tracing, field classification and
    // Wii MEM1 cached/uncached alias canonicalization without modifying memory.
    {
        runtime::ResetPpcAxPbObjectWriteTrace();
        ppc::PPCState trace_state{};
        trace_state.pc = 0x80101234u;
        trace_state.lr = 0x80105678u;
        constexpr std::uint32_t pb0 = runtime::PpcAxPbObjectWriteTrace::kPoolBegin;
        constexpr std::uint32_t pb1 = pb0 + runtime::PpcAxPbObjectWriteTrace::kPbStride;
        constexpr std::uint32_t pb2 = pb1 + runtime::PpcAxPbObjectWriteTrace::kPbStride;
        runtime::RecordPpcAxPbObjectWrite(&trace_state, pb0 + 0x10u, 2u, 1u,
            runtime::PpcAxPbStoreKind::Scalar16);
        runtime::RecordPpcAxPbObjectWrite(&trace_state, 0xC04478E8u, 4u, 0x12345678u,
            runtime::PpcAxPbStoreKind::Scalar32);
        runtime::RecordPpcAxPbObjectWrite(&trace_state, pb1 + 0x6Au, 8u, 0x11223344u,
            runtime::PpcAxPbStoreKind::Float64);
        runtime::RecordPpcAxPbObjectWrite(&trace_state, pb2 + 0x20u, 32u, 0u,
            runtime::PpcAxPbStoreKind::DataCacheBlockZero);
        const auto trace = runtime::GetPpcAxPbObjectWriteTrace();
        Check(trace.writes == 4u && trace.event_count == 4u &&
              trace.objects_touched == 3u && trace.object_writes[0] == 2u &&
              trace.object_writes[1] == 1u && trace.object_writes[2] == 1u,
              "DR-125 counts whole-object PPC stores and per-object coverage");
        Check(trace.running_field_writes == 1u && trace.source_type_field_writes == 1u &&
              trace.volume_region_writes == 1u && trace.data_cache_block_zero == 1u &&
              trace.scalar16 == 1u && trace.scalar32 == 1u && trace.float64 == 1u,
              "DR-125 classifies AX PB field overlaps and store instruction kinds");
        Check(trace.events[1].address == 0xC04478E8u &&
              trace.events[1].canonical_address == pb0 + 0x08u &&
              trace.events[1].pc == trace_state.pc && trace.events[1].lr == trace_state.lr,
              "DR-125 normalizes uncached MEM1 aliases while preserving PPC call sites");
        Check(trace.offset_byte_writes[0x10u] == 1u &&
              trace.offset_byte_writes[0x11u] == 1u &&
              trace.offset_byte_writes[0x08u] == 1u &&
              trace.offset_byte_writes[0x09u] == 1u,
              "DR-125 records exact byte offsets within the AX PB layout");

        runtime::GuestMemory memset_memory;
        std::string memset_error;
        Check(memset_memory.MapRegion(0x80010000u, 0x100u,
                                     runtime::RegionKind::Stack, memset_error),
              "maps a guest stack for the DR-127 memset caller test");
        Check(memset_memory.MapRegion(0x80123000u, 0x1000u,
                                     runtime::RegionKind::Text, memset_error),
              "maps a guest text region for the DR-127 call-site test");
        constexpr std::uint32_t memset_caller = 0x80123458u;
        (void)memset_memory.Write32(0x80010014u, memset_caller);
        constexpr std::uint32_t call_pc = memset_caller - 4u;
        const std::int32_t call_disp = static_cast<std::int32_t>(0x800065BCu - call_pc);
        const std::uint32_t call_instruction = 0x48000001u |
            (static_cast<std::uint32_t>(call_disp) & 0x03FFFFFCu);
        (void)memset_memory.Write32(call_pc, call_instruction);
        runtime::ResetPpcAxPbObjectWriteTrace();
        ppc::PPCState memset_state{};
        memset_state.pc = 0x80006560u;
        memset_state.gpr[1] = 0x80010000u;
        memset_state.gpr[4] = 0u;
        memset_state.gpr[5] = 0x140u;
        memset_state.gpr[31] = runtime::PpcAxPbObjectWriteTrace::kPoolBegin;
        runtime::RecordPpcAxPbObjectWrite(
            &memset_state, runtime::PpcAxPbObjectWriteTrace::kPoolBegin + 4u,
            4u, 0u, runtime::PpcAxPbStoreKind::Scalar32, &memset_memory);
        const auto memset_trace = runtime::GetPpcAxPbObjectWriteTrace();
        Check(memset_trace.memset_store_events == 1u &&
              memset_trace.first_memset_caller_lr == memset_caller &&
              memset_trace.first_memset_destination ==
                  runtime::PpcAxPbObjectWriteTrace::kPoolBegin &&
              memset_trace.first_memset_length == 0x140u &&
              memset_trace.first_memset_fill == 0u &&
              memset_trace.first_memset_call_instruction == call_instruction &&
              memset_trace.first_memset_call_target == 0x800065BCu,
              "DR-127 recovers the original caller, arguments and BL target from MM9 memset frame");
        runtime::ResetPpcAxPbObjectWriteTrace();
        ppc::PPCState non_memset_state{};
        non_memset_state.pc = 0x8010ACE8u;
        non_memset_state.lr = 0x8010ACB0u;
        runtime::RecordPpcAxPbObjectWrite(
            &non_memset_state, runtime::PpcAxPbObjectWriteTrace::kPoolBegin + 0x10u,
            2u, 1u, runtime::PpcAxPbStoreKind::Scalar16);
        runtime::RecordPpcAxPbObjectWrite(
            &non_memset_state, runtime::PpcAxPbObjectWriteTrace::kPoolBegin + 0x6Au,
            2u, 0x7F00u, runtime::PpcAxPbStoreKind::Scalar16);
        memset_state.pc = 0x80006560u;
        (void)memset_memory.Write32(0x80010014u, 0x800042BCu);
        runtime::RecordPpcAxPbObjectWrite(
            &memset_state, runtime::PpcAxPbObjectWriteTrace::kPoolBegin + 0x20u,
            4u, 0u, runtime::PpcAxPbStoreKind::Scalar32, &memset_memory);
        const auto non_memset_trace = runtime::GetPpcAxPbObjectWriteTrace();
        Check(non_memset_trace.non_memset_writes == 2u &&
              non_memset_trace.non_memset_nonzero_values == 2u &&
              non_memset_trace.non_memset_event_count == 2u &&
              non_memset_trace.non_memset_writer_count == 1u,
              "DR-128 separates guest PB writes from the retail BSS memset loop");
        Check(non_memset_trace.non_memset_writers[0].pc == non_memset_state.pc &&
              non_memset_trace.non_memset_writers[0].lr == non_memset_state.lr &&
              non_memset_trace.non_memset_writers[0].writes == 2u &&
              non_memset_trace.non_memset_writers[0].nonzero_values == 2u &&
              non_memset_trace.non_memset_events[0].canonical_address ==
                  runtime::PpcAxPbObjectWriteTrace::kPoolBegin + 0x10u &&
              non_memset_trace.non_memset_events[1].canonical_address ==
                  runtime::PpcAxPbObjectWriteTrace::kPoolBegin + 0x6Au,
              "DR-128 retains guest PC/LR and exact PB offsets for post-BSS writes");

        // A saved LR other than the startup call is kept.
        (void)memset_memory.Write32(0x80010014u, memset_caller);
        runtime::ResetPpcAxPbObjectWriteTrace();
        runtime::RecordPpcAxPbObjectWrite(
            &memset_state, runtime::PpcAxPbObjectWriteTrace::kPoolBegin + 0x20u,
            4u, 0u, runtime::PpcAxPbStoreKind::Scalar32, &memset_memory);
        Check(runtime::GetPpcAxPbObjectWriteTrace().non_memset_writes == 1u,
              "DR-129 keeps memset writes from callers other than startup");
        (void)memset_memory.Write32(0x80010014u, 0x800042BCu);
        runtime::ResetPpcAxPbObjectWriteTrace();
        runtime::RecordPpcAxPbObjectWrite(
            &memset_state, runtime::PpcAxPbObjectWriteTrace::kPoolBegin + 0x20u,
            4u, 0u, runtime::PpcAxPbStoreKind::Scalar32, &memset_memory);
        Check(runtime::GetPpcAxPbObjectWriteTrace().non_memset_writes == 0u,
              "DR-129 excludes the startup BSS clear");
    }

    // DR-134: watch the retail MM9 sound-manager control block and the
    // actual state-dispatch byte. Also verify cached/uncached MEM1 aliases.
    {
        runtime::GuestMemory sound_state_memory;
        std::string sound_state_error;
        Check(sound_state_memory.MapRegion(0x8038D000u, 0x2000u,
                                           runtime::RegionKind::Data, sound_state_error),
              "maps the MM9 sound-manager region for the DR-134 writer test");
        Check(sound_state_memory.MapRegion(0x802DC000u, 0x1000u,
                                           runtime::RegionKind::Data, sound_state_error),
              "maps the MM9 dispatcher-state region for the DR-134 writer test");
        ppc::PPCState sound_state{};
        sound_state.pc = 0x800D55D8u;
        sound_state.lr = 0x800D55B4u;
        (void)sound_state_memory.Write8(0x8038E02Au, 0u);
        (void)sound_state_memory.Write8(0x802DC120u, 0u);
        runtime::ResetPpcMm9SoundStateWriteTrace();
        Check(sound_state_memory.Write8(0x8038E02Au, 1u),
              "writes the MM9 sound-manager request-enable byte");
        runtime::RecordPpcAxPbObjectWrite(&sound_state, 0xC038E02Au, 1u, 1u,
            runtime::PpcAxPbStoreKind::Scalar8, &sound_state_memory);
        sound_state.pc = 0x8000BFC4u;
        Check(sound_state_memory.Write8(0x802DC120u, 2u),
              "writes the byte consumed by fn_8000BFC4");
        runtime::RecordPpcAxPbObjectWrite(&sound_state, 0x802DC120u, 1u, 2u,
            runtime::PpcAxPbStoreKind::Scalar8, &sound_state_memory);
        const auto sound_state_trace = runtime::GetPpcMm9SoundStateWriteTrace();
        Check(sound_state_trace.writes == 2u &&
              sound_state_trace.watched_writes[4] == 1u &&
              sound_state_trace.watched_writes[10] == 1u &&
              sound_state_trace.event_count == 2u,
              "DR-134 captures writes to the sound-enable and actual dispatch-state bytes");
        Check(sound_state_trace.events[0].canonical_address == 0x8038E02Au &&
              sound_state_trace.events[0].watched_address == 0x8038E02Au &&
              sound_state_trace.events[0].observed_byte == 1u &&
              sound_state_trace.events[1].watched_address == 0x802DC120u &&
              sound_state_trace.events[1].observed_byte == 2u,
              "DR-134 reports canonical aliases, writer PCs, and post-store state values");
    }

    // DR-132: frame-update SDA gates are traced by the common PPC store hook.
    {
        runtime::GuestMemory gate_memory;
        std::string gate_error;
        Check(gate_memory.MapRegion(0x804EE000u, 0x1000u,
                                    runtime::RegionKind::Data, gate_error),
              "maps the guest SDA page for the DR-132 frame-gate writer test");
        ppc::PPCState gate_state{};
        gate_state.pc = 0x8009DBECu;
        gate_state.lr = 0x8009DB00u;
        gate_state.gpr[13] = 0x804F4660u;
        constexpr std::uint32_t gate_a = 0x804EE880u;
        constexpr std::uint32_t gate_b = 0x804EE881u;
        (void)gate_memory.Write8(gate_a, 0u);
        (void)gate_memory.Write8(gate_b, 0u);
        runtime::ResetPpcMm9FrameGateWriteTrace();
        Check(gate_memory.Write8(gate_a, 1u),
              "writes the first frame-gate byte in guest memory");
        runtime::RecordPpcAxPbObjectWrite(&gate_state, gate_a, 1u, 1u,
            runtime::PpcAxPbStoreKind::Scalar8, &gate_memory);
        gate_state.pc = 0x8009DBF4u;
        Check(gate_memory.Write16(gate_b, 0x0203u),
              "writes a halfword overlapping the second frame-gate byte");
        runtime::RecordPpcAxPbObjectWrite(&gate_state, gate_b, 2u, 0x0203u,
            runtime::PpcAxPbStoreKind::Scalar16, &gate_memory);
        const auto gate_trace = runtime::GetPpcMm9FrameGateWriteTrace();
        Check(gate_trace.writes == 2u && gate_trace.gate_writes[0] == 1u &&
              gate_trace.gate_writes[1] == 1u && gate_trace.event_count == 2u,
              "DR-132 observes stores overlapping both frame-update SDA gate bytes");
        Check(gate_trace.events[0].pc == 0x8009DBECu &&
              gate_trace.events[0].watched_address == gate_a &&
              gate_trace.events[0].observed_byte == 1u &&
              gate_trace.events[1].pc == 0x8009DBF4u &&
              gate_trace.events[1].watched_address == gate_b &&
              gate_trace.events[1].observed_byte == 2u &&
              gate_trace.events[1].width == 2u,
              "DR-132 retains writer PC, target byte, width, and post-store value");
    }

    std::printf("\n%d failure(s)\n", failures);
    return failures == 0 ? 0 : 1;
}

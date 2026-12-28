#include "double_rock/paired_single_runtime.hpp"

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>
#include <string>

using namespace double_rock::ppc;
namespace {
int failures = 0;
void Check(bool ok, const char* label) {
    if (!ok) { ++failures; std::cerr << "FAIL: " << label << '\n'; }
}
std::uint64_t Bits(double v) { std::uint64_t b{}; std::memcpy(&b, &v, 8); return b; }
double Dbl(std::uint64_t b) { double v{}; std::memcpy(&v, &b, 8); return v; }
std::uint32_t FBits(float v) { std::uint32_t b{}; std::memcpy(&b, &v, 4); return b; }

// Sparse big-endian guest memory for tests; only [0x1000,0x1100) is mapped.
struct TestMemory {
    std::map<std::uint32_t, std::uint8_t> bytes;
    static bool Mapped(std::uint32_t a, unsigned n) { return a >= 0x1000u && a + n <= 0x1100u; }
    static bool Read(void* c, std::uint32_t a, unsigned n, std::uint32_t& v) noexcept {
        if (!Mapped(a, n)) return false;
        auto& m = static_cast<TestMemory*>(c)->bytes;
        v = 0;
        for (unsigned i = 0; i < n; ++i) v = (v << 8) | m[a + i];
        return true;
    }
    static bool Write(void* c, std::uint32_t a, unsigned n, std::uint32_t v) noexcept {
        if (!Mapped(a, n)) return false;
        auto& m = static_cast<TestMemory*>(c)->bytes;
        for (unsigned i = 0; i < n; ++i) m[a + i] = static_cast<std::uint8_t>(v >> (8u * (n - 1 - i)));
        return true;
    }
    PairedGuestMemory View() { return PairedGuestMemory{this, &Read, &Write}; }
    void Put32(std::uint32_t a, std::uint32_t v) { Write(this, a, 4, v); }
    std::uint32_t Get(std::uint32_t a, unsigned n) { std::uint32_t v = 0; Read(this, a, n, v); return v; }
};

// psq_l/psq_lu/psq_st/psq_stu D-form: op FRT RA W I d(12)
std::uint32_t PsqD(unsigned op, unsigned fr, unsigned ra, bool w, unsigned i, unsigned d) {
    return (op << 26) | (fr << 21) | (ra << 16) | (w ? 0x8000u : 0u) | (i << 12) | (d & 0xfffu);
}
// psq_lx etc: 4 FRT RA RB W I XO6 0
std::uint32_t PsqX(unsigned xo6, unsigned fr, unsigned ra, unsigned rb, bool w, unsigned i) {
    return (4u << 26) | (fr << 21) | (ra << 16) | (rb << 11) | (w ? 0x400u : 0u) | (i << 7) | (xo6 << 1);
}
std::uint32_t Gqr(unsigned st_type, int st_scale, unsigned ld_type, int ld_scale) {
    return (st_type & 7u) | ((static_cast<unsigned>(st_scale) & 63u) << 8) |
           ((ld_type & 7u) << 16) | ((static_cast<unsigned>(ld_scale) & 63u) << 24);
}
std::uint32_t AForm(unsigned fd, unsigned fa, unsigned fb, unsigned fc, unsigned xo5) {
    return (4u << 26) | (fd << 21) | (fa << 16) | (fb << 11) | (fc << 6) | (xo5 << 1);
}
std::uint32_t XForm(unsigned fd, unsigned fa, unsigned fb, unsigned xo10) {
    return (4u << 26) | (fd << 21) | (fa << 16) | (fb << 11) | (xo10 << 1);
}
void SetPair(PPCState& s, unsigned r, double p0, double p1) { s.fpr[r] = Bits(p0); s.ps1[r] = Bits(p1); }
bool Pair(const PPCState& s, unsigned r, double p0, double p1) {
    return Dbl(s.fpr[r]) == p0 && Dbl(s.ps1[r]) == p1;
}
}

int main() {
    // ---- GQR field helpers
    QuantType t{};
    Check(DecodeQuantType(0, t) && t == QuantType::Float, "type 0 is float");
    Check(DecodeQuantType(4, t) && t == QuantType::U8 && QuantElementSize(t) == 1, "type 4 is u8");
    Check(DecodeQuantType(5, t) && t == QuantType::U16 && QuantElementSize(t) == 2, "type 5 is u16");
    Check(DecodeQuantType(6, t) && t == QuantType::S8, "type 6 is s8");
    Check(DecodeQuantType(7, t) && t == QuantType::S16, "type 7 is s16");
    Check(!DecodeQuantType(1, t) && !DecodeQuantType(2, t) && !DecodeQuantType(3, t),
          "reserved quantization types are rejected");
    Check(DecodeQuantScale(0) == 0 && DecodeQuantScale(31) == 31 &&
          DecodeQuantScale(32) == -32 && DecodeQuantScale(63) == -1,
          "scale is 6-bit two's complement");

    // ---- element conversions
    Check(DequantizeElement(QuantType::U8, 0, 200) == 200.0, "u8 dequantizes unsigned");
    Check(DequantizeElement(QuantType::S8, 0, 0xFF) == -1.0, "s8 dequantizes signed");
    Check(DequantizeElement(QuantType::S16, 8, 0x0100) == 1.0, "load scale 8 divides by 256");
    Check(DequantizeElement(QuantType::U16, -2, 3) == 12.0, "negative load scale multiplies");
    Check(QuantizeElement(QuantType::U8, 0, 300.0) == 255u, "u8 store saturates high");
    Check(QuantizeElement(QuantType::U8, 0, -5.0) == 0u, "u8 store saturates low to zero");
    Check(QuantizeElement(QuantType::S8, 0, -200.0) == 0x80u, "s8 store saturates to -128");
    Check(QuantizeElement(QuantType::S8, 0, 127.9) == 127u, "s8 store truncates toward zero");
    Check(QuantizeElement(QuantType::S8, 0, -1.9) == 0xFFu, "s8 negative truncates toward zero");
    Check(QuantizeElement(QuantType::S16, 8, 1.0) == 256u, "store scale 8 multiplies by 256");
    Check(QuantizeElement(QuantType::S16, 0, std::nan("")) == 0x8000u, "NaN becomes the type minimum");
    Check(QuantizeElement(QuantType::Float, 0, 1.5) == FBits(1.5f), "float store narrows to binary32");

    TestMemory mem;
    PPCState st{};

    // ---- psq_l float, W=0 and W=1
    st.gqr[0] = Gqr(0, 0, 0, 0);
    mem.Put32(0x1000, FBits(1.5f));
    mem.Put32(0x1004, FBits(-2.25f));
    SetPair(st, 5, 9.0, 9.0);
    Check(ExecutePairedQuantizedLoad(&st, 0x1000, PsqD(56, 3, 1, false, 0, 0), mem.View()) == 0 &&
          Pair(st, 3, 1.5, -2.25), "psq_l float W=0 loads both lanes");
    Check(ExecutePairedQuantizedLoad(&st, 0x1000, PsqD(56, 3, 1, true, 0, 0), mem.View()) == 0 &&
          Pair(st, 3, 1.5, 1.0), "psq_l W=1 loads ps0 and sets ps1 to 1.0");

    // ---- psq_l u8 / s16 with scale, using other GQRs
    st.gqr[2] = Gqr(0, 0, 4, 1);   // u8, ld_scale 1 => value/2
    mem.bytes[0x1010] = 10; mem.bytes[0x1011] = 255;
    Check(ExecutePairedQuantizedLoad(&st, 0x1010, PsqD(56, 4, 1, false, 2, 0), mem.View()) == 0 &&
          Pair(st, 4, 5.0, 127.5), "psq_l u8 with ld_scale 1");
    st.gqr[3] = Gqr(0, 0, 7, 8);   // s16, ld_scale 8
    mem.Write(&mem, 0x1020, 2, 0x0100); mem.Write(&mem, 0x1022, 2, 0xFF00);
    Check(ExecutePairedQuantizedLoad(&st, 0x1020, PsqD(56, 4, 1, false, 3, 0), mem.View()) == 0 &&
          Pair(st, 4, 1.0, -1.0), "psq_l s16 is big-endian and signed");
    st.gqr[4] = Gqr(0, 0, 6, 0);   // s8
    mem.bytes[0x1030] = 0x80; mem.bytes[0x1031] = 0x7F;
    Check(ExecutePairedQuantizedLoad(&st, 0x1030, PsqD(56, 4, 1, false, 4, 0), mem.View()) == 0 &&
          Pair(st, 4, -128.0, 127.0), "psq_l s8 sign-extends");
    st.gqr[5] = Gqr(0, 0, 5, 0);   // u16
    mem.Write(&mem, 0x1040, 2, 0xFFFF); mem.Write(&mem, 0x1042, 2, 0x0001);
    Check(ExecutePairedQuantizedLoad(&st, 0x1040, PsqD(56, 4, 1, false, 5, 0), mem.View()) == 0 &&
          Pair(st, 4, 65535.0, 1.0), "psq_l u16 zero-extends");

    // ---- psq_lx decode path and psq_lu (update is generated code, runtime is identical)
    Check(ExecutePairedQuantizedLoad(&st, 0x1000, PsqX(6, 6, 1, 2, false, 0), mem.View()) == 0 &&
          Pair(st, 6, 1.5, -2.25), "psq_lx uses the indexed field layout");
    Check(ExecutePairedQuantizedLoad(&st, 0x1000, PsqD(57, 7, 1, false, 0, 8), mem.View()) == 0 &&
          Pair(st, 7, 1.5, -2.25), "psq_lu shares psq_l semantics");

    // ---- load faults leave destination untouched
    SetPair(st, 8, 7.0, 8.0);
    Check(ExecutePairedQuantizedLoad(&st, 0x2000, PsqD(56, 8, 1, false, 0, 0), mem.View()) == kPairedFaultMemory &&
          Pair(st, 8, 7.0, 8.0), "unmapped psq_l faults and does not modify the FPR pair");
    Check(ExecutePairedQuantizedLoad(&st, 0x10FC, PsqD(56, 8, 1, false, 0, 0), mem.View()) == kPairedFaultMemory &&
          Pair(st, 8, 7.0, 8.0), "second element crossing out of mapped memory faults atomically");
    st.gqr[6] = Gqr(0, 0, 2, 0);
    Check(ExecutePairedQuantizedLoad(&st, 0x1000, PsqD(56, 8, 1, false, 6, 0), mem.View()) == kPairedFaultUnsupported &&
          Pair(st, 8, 7.0, 8.0), "reserved load type faults as unsupported");

    // ---- stores
    st.gqr[0] = Gqr(0, 0, 0, 0);
    SetPair(st, 9, 3.5, -4.5);
    Check(ExecutePairedQuantizedStore(&st, 0x1050, PsqD(60, 9, 1, false, 0, 0), mem.View()) == 0 &&
          mem.Get(0x1050, 4) == FBits(3.5f) && mem.Get(0x1054, 4) == FBits(-4.5f),
          "psq_st float W=0 stores both lanes");
    {
        struct PortLog { std::uint32_t addr[4]; std::uint32_t val[4]; unsigned n; } log{};
        PairedGuestMemory port{&log,
            nullptr,
            [](void* c, std::uint32_t a, unsigned n, std::uint32_t val) noexcept {
                auto* l = static_cast<PortLog*>(c);
                if (n != 4u || l->n >= 4u) return false;
                l->addr[l->n] = a; l->val[l->n] = val; ++l->n; return true;
            },
            [](void*, std::uint32_t a) noexcept { return a == 0xCC008000u; }};
        Check(ExecutePairedQuantizedStore(&st, 0xCC008000u, PsqD(60, 9, 1, false, 0, 0), port) == 0 &&
              log.n == 2u && log.addr[0] == 0xCC008000u && log.addr[1] == 0xCC008000u &&
              log.val[0] == FBits(3.5f) && log.val[1] == FBits(-4.5f),
              "psq_st to a fixed port sends both lanes, in order, to the same address");
        log = {};
        Check(ExecutePairedQuantizedStore(&st, 0xCC008004u, PsqD(60, 9, 1, false, 0, 0), port) == 0 &&
              log.n == 2u && log.addr[0] == 0xCC008004u && log.addr[1] == 0xCC008008u,
              "psq_st to a non-port address still advances the address between lanes");
    }
    mem.Put32(0x1060, 0xDEADBEEFu); mem.Put32(0x1064, 0xCAFEBABEu);
    Check(ExecutePairedQuantizedStore(&st, 0x1060, PsqD(60, 9, 1, true, 0, 0), mem.View()) == 0 &&
          mem.Get(0x1060, 4) == FBits(3.5f) && mem.Get(0x1064, 4) == 0xCAFEBABEu,
          "psq_st W=1 stores only ps0");
    st.gqr[1] = Gqr(4, 0, 0, 0); // u8 store
    SetPair(st, 10, 300.0, 7.9);
    Check(ExecutePairedQuantizedStore(&st, 0x1070, PsqD(60, 10, 1, false, 1, 0), mem.View()) == 0 &&
          mem.Get(0x1070, 1) == 255u && mem.Get(0x1071, 1) == 7u,
          "psq_st u8 saturates and truncates");
    st.gqr[1] = Gqr(7, 8, 0, 0); // s16, st_scale 8
    SetPair(st, 10, 1.0, -1.0);
    Check(ExecutePairedQuantizedStore(&st, 0x1080, PsqD(60, 10, 1, false, 1, 0), mem.View()) == 0 &&
          mem.Get(0x1080, 2) == 0x0100u && mem.Get(0x1082, 2) == 0xFF00u,
          "psq_st s16 applies the store scale and stores big-endian");
    Check(ExecutePairedQuantizedStore(&st, 0x1000 - 4, PsqD(60, 10, 1, false, 1, 0), mem.View()) == kPairedFaultMemory,
          "unmapped psq_st faults");
    Check(ExecutePairedQuantizedStore(&st, 0x1090, PsqX(7, 10, 1, 2, false, 1), mem.View()) == 0 &&
          mem.Get(0x1090, 2) == 0x0100u, "psq_stx decodes the indexed layout");
    Check(ExecutePairedQuantizedStore(&st, 0x1090, PsqD(56, 10, 1, false, 1, 0), mem.View()) == kPairedFaultUnsupported,
          "store entry point rejects load encodings");

    // ---- paired arithmetic
    PPCState p{};
    SetPair(p, 1, 3.0, 5.0); SetPair(p, 2, 2.0, 4.0); SetPair(p, 3, 10.0, 20.0);
    Check(ExecutePairedSingleOperation(&p, AForm(4, 1, 2, 0, 21)) && Pair(p, 4, 5.0, 9.0), "ps_add");
    Check(ExecutePairedSingleOperation(&p, AForm(4, 1, 2, 0, 20)) && Pair(p, 4, 1.0, 1.0), "ps_sub");
    Check(ExecutePairedSingleOperation(&p, AForm(4, 1, 0, 2, 25)) && Pair(p, 4, 6.0, 20.0), "ps_mul uses FRC");
    Check(ExecutePairedSingleOperation(&p, AForm(4, 1, 2, 0, 18)) && Pair(p, 4, 1.5, 1.25), "ps_div");
    Check(ExecutePairedSingleOperation(&p, AForm(4, 1, 3, 2, 29)) && Pair(p, 4, 16.0, 40.0), "ps_madd = a*c+b");
    Check(ExecutePairedSingleOperation(&p, AForm(4, 1, 3, 2, 28)) && Pair(p, 4, -4.0, 0.0), "ps_msub = a*c-b");
    Check(ExecutePairedSingleOperation(&p, AForm(4, 1, 3, 2, 31)) && Pair(p, 4, -16.0, -40.0), "ps_nmadd");
    Check(ExecutePairedSingleOperation(&p, AForm(4, 1, 3, 2, 30)) && Pair(p, 4, 4.0, -0.0), "ps_nmsub");
    Check(ExecutePairedSingleOperation(&p, AForm(4, 1, 0, 2, 12)) && Pair(p, 4, 6.0, 10.0), "ps_muls0 broadcasts c.ps0");
    Check(ExecutePairedSingleOperation(&p, AForm(4, 1, 0, 2, 13)) && Pair(p, 4, 12.0, 20.0), "ps_muls1 broadcasts c.ps1");
    Check(ExecutePairedSingleOperation(&p, AForm(4, 1, 3, 2, 14)) && Pair(p, 4, 16.0, 30.0), "ps_madds0");
    Check(ExecutePairedSingleOperation(&p, AForm(4, 1, 3, 2, 15)) && Pair(p, 4, 22.0, 40.0), "ps_madds1");
    Check(ExecutePairedSingleOperation(&p, AForm(4, 1, 3, 2, 10)) && Pair(p, 4, 23.0, 4.0), "ps_sum0 = a0+b1, c1");
    Check(ExecutePairedSingleOperation(&p, AForm(4, 1, 3, 2, 11)) && Pair(p, 4, 2.0, 23.0), "ps_sum1 = c0, a0+b1");
    SetPair(p, 5, -1.0, 1.0);
    Check(ExecutePairedSingleOperation(&p, AForm(4, 5, 2, 3, 23)) && Pair(p, 4, 2.0, 20.0),
          "ps_sel picks FRB when FRA<0 and FRC when FRA>=0");
    Check(ExecutePairedSingleOperation(&p, XForm(4, 0, 1, 72)) && Pair(p, 4, 3.0, 5.0), "ps_mr copies both lanes");
    Check(ExecutePairedSingleOperation(&p, XForm(4, 0, 1, 40)) && Pair(p, 4, -3.0, -5.0), "ps_neg");
    Check(ExecutePairedSingleOperation(&p, XForm(4, 0, 5, 264)) && Pair(p, 4, 1.0, 1.0), "ps_abs");
    Check(ExecutePairedSingleOperation(&p, XForm(4, 0, 1, 136)) && Pair(p, 4, -3.0, -5.0), "ps_nabs");
    Check(ExecutePairedSingleOperation(&p, XForm(4, 1, 2, 528)) && Pair(p, 4, 3.0, 2.0), "ps_merge00");
    Check(ExecutePairedSingleOperation(&p, XForm(4, 1, 2, 560)) && Pair(p, 4, 3.0, 4.0), "ps_merge01");
    Check(ExecutePairedSingleOperation(&p, XForm(4, 1, 2, 592)) && Pair(p, 4, 5.0, 2.0), "ps_merge10");
    Check(ExecutePairedSingleOperation(&p, XForm(4, 1, 2, 624)) && Pair(p, 4, 5.0, 4.0), "ps_merge11");
    Check(ExecutePairedSingleOperation(&p, AForm(1, 1, 2, 0, 21)) && Pair(p, 1, 5.0, 9.0),
          "destination may alias a source (both lanes computed before writeback)");
    SetPair(p, 1, 3.0, 5.0);
    Check(ExecutePairedSingleOperation(&p, XForm(1, 1, 1, 592)) && Pair(p, 1, 5.0, 3.0),
          "ps_merge10 with FRD=FRA=FRB swaps lanes");

    Check(!ExecutePairedSingleOperation(&p, AForm(4, 1, 2, 0, 21) | 1u), "Rc=1 paired op rejected");
    Check(!ExecutePairedSingleOperation(&p, AForm(4, 1, 2, 7, 25)), "ps_mul rejects nonzero reserved FRB");
    Check(!ExecutePairedSingleOperation(&p, AForm(4, 1, 2, 3, 21)), "ps_add rejects nonzero reserved FRC");
    Check(!ExecutePairedSingleOperation(&p, XForm(4, 7, 1, 72)), "ps_mr rejects nonzero reserved FRA");
    Check(!ExecutePairedSingleOperation(&p, AForm(4, 1, 2, 0, 24)), "ps_res is not modeled");
    // Lane 0 and lane 1 order differently here, so a wrong lane is caught.
    for (const std::uint32_t xo : {0u, 32u, 64u, 96u}) {
        SetPair(p, 1, 10.0, 4.0); SetPair(p, 2, 20.0, -3.0);
        p.cr = 0u;
        const std::uint32_t cmp = (4u << 26) | (1u << 16) | (2u << 11) | (xo << 1);
        const std::uint32_t expected = (xo & 64u) != 0u ? 4u : 8u;
        Check(ExecutePairedSingleOperation(&p, cmp) && (p.cr >> 28) == expected,
              "ps_cmpu0/cmpo0/cmpu1/cmpo1 compare their own lane");
    }
    SetPair(p, 1, 10.0, -3.0); SetPair(p, 2, 20.0, 4.0);
    p.cr = 0xA5A5A5A5u;
    const std::uint32_t ps_cmpu1 = (4u << 26) | (3u << 23) | (1u << 16) | (2u << 11) | (64u << 1);
    Check(ExecutePairedSingleOperation(&p, ps_cmpu1) && ((p.cr >> 16) & 0xFu) == 8u &&
          (p.cr & 0xFF00FFFFu) == (0xA5A5A5A5u & 0xFF00FFFFu),
          "ps_cmpu1 compares the second lane and updates only its selected CR field");
    SetPair(p, 1, 10.0, std::numeric_limits<double>::quiet_NaN());
    Check(ExecutePairedSingleOperation(&p, ps_cmpu1) && ((p.cr >> 16) & 0xFu) == 1u,
          "ps_cmpu1 records unordered for a NaN in the second lane");

    p.memory_fault = 0;
    PairedSingleCallback(&p, AForm(4, 1, 2, 0, 21));
    Check(p.memory_fault == 0, "callback executes a supported op");
    PairedSingleCallback(&p, AForm(4, 1, 2, 0, 24));
    Check(p.memory_fault == kPairedFaultUnsupported, "callback marks unsupported paired op as a fault");

    PPCState bind_state{};
    bind_state.paired_single_callback = 0x12345678u;
    std::string bind_error;
    const bool bound = BindPairedSingleCallback(bind_state, bind_error);
    if (sizeof(void*) == 4) {
        Check(bound && bind_state.paired_single_callback != 0u, "32-bit target binds paired callback");
    } else {
        Check(!bound && !bind_error.empty() && bind_state.paired_single_callback == 0x12345678u,
              "64-bit host rejects pointer truncation without modifying state");
    }

    if (failures != 0) {
        std::cerr << failures << " paired-single runtime test(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "Paired-single runtime tests passed\n";
    return EXIT_SUCCESS;
}

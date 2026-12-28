#include "double_rock/cnt_ppc_hook_bridge.hpp"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>
#include <sys/stat.h>
#include <unistd.h>

using double_rock::cnt::ContentStore;
using double_rock::cnt::CntPpcHookBridge;
using double_rock::cnt::GuestCntApi;
using double_rock::cnt::GuestMemoryAccess;
namespace Mm9CntEntry = double_rock::cnt::Mm9CntEntry;
using double_rock::ppc::GuestFunctionHookStatus;
using double_rock::ppc::GuestFunctionHookTable;
using double_rock::ppc::PPCState;

namespace {
int failures = 0;
void check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "[FAIL] " << message << "\n";
        ++failures;
    } else {
        std::cout << "[PASS] " << message << "\n";
    }
}
void put16(std::vector<unsigned char>& b, std::size_t o, unsigned v) {
    b[o] = static_cast<unsigned char>(v >> 8);
    b[o + 1] = static_cast<unsigned char>(v);
}
void put32(std::vector<unsigned char>& b, std::size_t o, unsigned v) {
    b[o] = static_cast<unsigned char>(v >> 24);
    b[o + 1] = static_cast<unsigned char>(v >> 16);
    b[o + 2] = static_cast<unsigned char>(v >> 8);
    b[o + 3] = static_cast<unsigned char>(v);
}
void put64(std::vector<unsigned char>& b, std::size_t o, std::uint64_t v) {
    put32(b, o, static_cast<unsigned>(v >> 32));
    put32(b, o + 4, static_cast<unsigned>(v));
}
std::vector<unsigned char> make_u8() {
    const std::size_t root = 0x20u;
    const std::size_t node_count = 4u;
    const std::string names("\0dir\0file.bin\0top.bin\0", 22u);
    const std::size_t header_size = node_count * 12u + names.size();
    const std::size_t data_offset = 0x80u;
    std::vector<unsigned char> b(data_offset + 7u, 0u);
    put32(b, 0u, 0x55AA382Du);
    put32(b, 4u, static_cast<unsigned>(root));
    put32(b, 8u, static_cast<unsigned>(header_size));
    put32(b, 12u, static_cast<unsigned>(data_offset));
    put32(b, root, 0x01000000u);
    put32(b, root + 4u, 0u);
    put32(b, root + 8u, static_cast<unsigned>(node_count));
    put32(b, root + 12u, 0x01000001u);
    put32(b, root + 16u, 0u);
    put32(b, root + 20u, 3u);
    put32(b, root + 24u, 5u);
    put32(b, root + 28u, static_cast<unsigned>(data_offset));
    put32(b, root + 32u, 4u);
    put32(b, root + 36u, 14u);
    put32(b, root + 40u, static_cast<unsigned>(data_offset + 4u));
    put32(b, root + 44u, 3u);
    std::memcpy(&b[root + node_count * 12u], names.data(), names.size());
    std::memcpy(&b[data_offset], "DATA", 4u);
    std::memcpy(&b[data_offset + 4u], "TOP", 3u);
    return b;
}
struct Fixture {
    std::string root;
    std::string apps;
    std::string tmd;
    bool owns_root;
    Fixture() : owns_root(false) {
        char pattern[] = "/tmp/double-rock-cnt-ppc-XXXXXX";
        char* made = mkdtemp(pattern);
        if (made != NULL) { root = made; owns_root = true; }
        else root = "/tmp/double-rock-cnt-ppc-fallback";
        apps = root + "/apps";
        mkdir(apps.c_str(), 0700);
        tmd = root + "/title.tmd";
    }
    ~Fixture() {
        if (!owns_root) return;
        std::remove((apps + "/00000001.app").c_str());
        std::remove(tmd.c_str());
        rmdir(apps.c_str());
        rmdir(root.c_str());
    }
    void write() {
        const std::vector<unsigned char> app = make_u8();
        std::vector<unsigned char> tmd_bytes(0x140u + 0xA4u + 0x24u, 0u);
        put32(tmd_bytes, 0u, 0x00010001u);
        put64(tmd_bytes, 0x140u + 0x4Cu, 0x0001000577523945ULL);
        put16(tmd_bytes, 0x140u + 0x9Eu, 1u);
        put32(tmd_bytes, 0x140u + 0xA4u, 1u);
        put16(tmd_bytes, 0x140u + 0xA8u, 7u);
        put16(tmd_bytes, 0x140u + 0xAAu, 0x4001u);
        put64(tmd_bytes, 0x140u + 0xACu, app.size());
        std::ofstream tmd_out(tmd.c_str(), std::ios::binary);
        tmd_out.write(reinterpret_cast<const char*>(&tmd_bytes[0]), tmd_bytes.size());
        std::ofstream app_out((apps + "/00000001.app").c_str(), std::ios::binary);
        app_out.write(reinterpret_cast<const char*>(&app[0]), app.size());
    }
};
struct GuestRam {
    static const std::uint32_t base = 0x1000u;
    static const std::uint32_t mm9_table_base = 0x80383E70u;
    std::vector<unsigned char> bytes;
    std::vector<unsigned char> mm9_table;
    GuestRam() : bytes(0x1000u, 0u), mm9_table(0x7488u, 0u) {}
    bool transfer(std::uint32_t address, void* buffer, std::size_t length,
                  bool write_to_guest) {
        if (buffer == NULL && length != 0u) return false;
        std::vector<unsigned char>* region = NULL;
        std::uint64_t offset = 0u;
        if (address >= base) {
            offset = static_cast<std::uint64_t>(address) - base;
            if (offset <= bytes.size() &&
                length <= bytes.size() - static_cast<std::size_t>(offset))
                region = &bytes;
        }
        if (region == NULL && address >= mm9_table_base) {
            offset = static_cast<std::uint64_t>(address) - mm9_table_base;
            if (offset <= mm9_table.size() &&
                length <= mm9_table.size() - static_cast<std::size_t>(offset))
                region = &mm9_table;
        }
        if (region == NULL) return false;
        if (length != 0u) {
            unsigned char* guest = region->data() + static_cast<std::size_t>(offset);
            if (write_to_guest) std::memcpy(guest, buffer, length);
            else std::memcpy(buffer, guest, length);
        }
        return true;
    }
    static bool read(void* context, std::uint32_t address, void* dst, std::size_t length) {
        GuestRam* ram = static_cast<GuestRam*>(context);
        return ram != NULL && ram->transfer(address, dst, length, false);
    }
    static bool write(void* context, std::uint32_t address, const void* src, std::size_t length) {
        GuestRam* ram = static_cast<GuestRam*>(context);
        return ram != NULL && ram->transfer(address, const_cast<void*>(src), length, true);
    }
};

bool invoke(GuestFunctionHookTable& hooks, PPCState& state,
            std::uint32_t entry, std::uint32_t resume, std::string& error) {
    state.pc = entry;
    state.lr = resume;
    return hooks.Dispatch(state, error) == GuestFunctionHookStatus::Executed &&
           state.pc == resume;
}
}

int main() {
    Fixture fixture;
    fixture.write();
    ContentStore store;
    check(store.mount(fixture.tmd, fixture.apps, 0x0001000577523945ULL) ==
          double_rock::cnt::Result::Ok, "MM9 CNT hook fixture mounts optional DLC content");

    GuestRam ram;
    GuestMemoryAccess memory = {&ram, &GuestRam::read, &GuestRam::write};
    GuestCntApi api(store, memory);
    GuestFunctionHookTable hooks;
    CntPpcHookBridge bridge(api);
    std::string error;
    check(bridge.RegisterMm9(hooks, error) && hooks.Size() == 11u,
          "registers all eleven verified MM9 CNT function entries");
    check(bridge.RegisterMm9(hooks, error) == false,
          "rejects duplicate MM9 CNT bridge registration");

    {   // DR-152: a DLC archive opens only from the DLC title that is present.
        GuestCntApi dlc_api(store, memory);
        std::uint32_t gpr[32]{};
        const auto open = [&](std::uint32_t high, std::uint32_t index) {
            gpr[3] = high; gpr[4] = 0x77523945u; gpr[5] = index; gpr[6] = 0x80002000u;
            return dlc_api.dispatch(double_rock::cnt::GuestCntCall::InitHandleTitle,
                                    gpr, error) && gpr[3] == 0u;
        };
        (void)dlc_api.dispatch(double_rock::cnt::GuestCntCall::Init, gpr, error);
        check(!open(0x00010005u, 1u), "no DLC opens without a DLC title");
        dlc_api.set_dlc_store(&store);
        const auto* first = store.record_at(0u);
        check(first != nullptr && open(0x00010005u, first->index) &&
              dlc_api.dlc_handles_opened() == 1u, "a present DLC pack opens");
        check(!open(0x00010001u, first->index) && !open(0x00010005u, 0x77u) &&
              dlc_api.dlc_handles_opened() == 1u,
              "another title or a missing pack does not");
    }

    PPCState state{};
    state.gpr[3] = 0xFFFFFFFFu;
    check(invoke(hooks, state, Mm9CntEntry::Init, 0x80001000u, error) &&
          state.gpr[3] == 0u && api.initialized(),
          "MM9 CNTInit hook initializes the host compatibility layer and resumes at LR");

    const std::uint32_t handle = GuestRam::base + 0x100u;
    const std::uint32_t allocator = GuestRam::base + 0x180u;
    state.gpr[3] = 7u;
    state.gpr[4] = handle;
    state.gpr[5] = allocator;
    check(invoke(hooks, state, Mm9CntEntry::InitHandle, 0x80001004u, error) &&
          state.gpr[3] == 0u && api.content_handle_count() == 1u,
          "CNTInitHandle maps r3 content index and r4 opaque handle");

    state.gpr[3] = 0xFFFFFFFFu;
    check(invoke(hooks, state, Mm9CntEntry::Init, 0x80001024u, error) &&
          state.gpr[3] == 0u && api.content_handle_count() == 1u,
          "repeated CNTInit preserves an already-open content handle");

    const char path[] = "dir/file.bin";
    const std::uint32_t path_address = GuestRam::base + 0x200u;
    const std::uint32_t file_info = GuestRam::base + 0x300u;
    const std::uint32_t destination = GuestRam::base + 0x400u;
    GuestRam::write(&ram, path_address, path, sizeof(path));
    state.gpr[3] = handle;
    state.gpr[4] = path_address;
    state.gpr[5] = file_info;
    check(invoke(hooks, state, Mm9CntEntry::Open, 0x80001008u, error) &&
          state.gpr[3] == 0u && api.file_info_count() == 1u,
          "CNTOpen resolves the requested U8 member through the MM9 hook");

    state.gpr[3] = file_info;
    check(invoke(hooks, state, Mm9CntEntry::GetLength, 0x8000100Cu, error) &&
          state.gpr[3] == 4u,
          "CNTGetLength returns the indexed member length");

    state.gpr[3] = file_info;
    state.gpr[4] = destination;
    state.gpr[5] = 2u;
    state.gpr[6] = 0xDEADBEEFu; // Real MM9 CNTRead does not consume r6 as an offset.
    check(invoke(hooks, state, Mm9CntEntry::Read, 0x80001010u, error) &&
          state.gpr[3] == 2u,
          "CNTRead reads the first bytes using its internal sequential cursor");
    char first[3] = {};
    GuestRam::read(&ram, destination, first, 2u);
    check(std::memcmp(first, "DA", 2u) == 0,
          "CNTRead writes the first sequential chunk to guest memory");

    state.gpr[3] = file_info;
    state.gpr[4] = destination + 2u;
    state.gpr[5] = 8u;
    state.gpr[6] = 0xBAADF00Du;
    check(invoke(hooks, state, Mm9CntEntry::Read, 0x80001014u, error) &&
          state.gpr[3] == 2u,
          "CNTRead advances the cursor and clips the next request at EOF");
    char second[3] = {};
    GuestRam::read(&ram, destination + 2u, second, 2u);
    check(std::memcmp(second, "TA", 2u) == 0,
          "CNTRead second call returns the remaining bytes in order");
    check(bridge.guest_call_count() == 7u,
          "CNT bridge counts guest calls dispatched through registered hooks");

    state.gpr[3] = file_info;
    state.gpr[4] = destination;
    state.gpr[5] = 1u;
    check(invoke(hooks, state, Mm9CntEntry::Read, 0x80001018u, error) &&
          state.gpr[3] == 0u,
          "CNTRead at EOF returns zero without changing guest memory");

    const char mode[] = ".";  // retail MM9 passes the root path "."
    const std::uint32_t mode_address = GuestRam::base + 0x500u;
    const std::uint32_t directory = GuestRam::base + 0x600u;
    const std::uint32_t dir_entry = GuestRam::base + 0x640u;
    GuestRam::write(&ram, mode_address, mode, sizeof(mode));
    state.gpr[3] = handle;
    state.gpr[4] = mode_address;
    state.gpr[5] = directory;
    check(invoke(hooks, state, Mm9CntEntry::OpenDir, 0x8000101Cu, error) &&
          state.gpr[3] == 1u && api.directory_handle_count() == 1u,
          "CNTOpenDir hook opens the MM9 U8 root directory");
    state.gpr[3] = directory;
    state.gpr[4] = dir_entry;
    check(invoke(hooks, state, Mm9CntEntry::ReadDir, 0x80001020u, error) &&
          state.gpr[3] == 1u,
          "CNTReadDir hook exposes directory entries to PPC guest code");
    state.gpr[3] = directory;
    state.gpr[4] = dir_entry;
    check(invoke(hooks, state, Mm9CntEntry::ReadDir, 0x80001024u, error) &&
          state.gpr[3] == 1u,
          "CNTReadDir hook exposes root-level file entries");
    state.gpr[3] = directory;
    check(invoke(hooks, state, Mm9CntEntry::CloseDir, 0x80001028u, error) &&
          state.gpr[3] == 1u && api.directory_handle_count() == 0u,
          "CNTCloseDir hook releases directory enumeration state");

    state.gpr[3] = file_info;
    check(invoke(hooks, state, Mm9CntEntry::Close, 0x8000101Cu, error) &&
          state.gpr[3] == 0u && api.file_info_count() == 0u,
          "CNTClose releases the guest file-info mapping");

    state.gpr[3] = handle;
    check(invoke(hooks, state, Mm9CntEntry::CloseHandle, 0x80001020u, error) &&
          state.gpr[3] == 0u && api.content_handle_count() == 0u,
          "CNTCloseHandle releases the guest content-handle mapping");

    bridge.Unregister();
    check(!bridge.registered() && hooks.Size() == 0u,
          "unregisters every MM9 CNT function hook");
    check(bridge.guest_call_count() == 14u,
          "CNT invocation count remains available after hook unregistration");

    std::cout << (failures == 0 ? "MM9 CNT PPC hook bridge tests passed\n" :
                  "MM9 CNT PPC hook bridge tests failed\n");
    return failures == 0 ? 0 : 1;
}

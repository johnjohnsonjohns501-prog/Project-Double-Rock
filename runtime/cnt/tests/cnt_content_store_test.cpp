#include "double_rock/cnt_content_store.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>
#include <sys/stat.h>
#include <unistd.h>

using double_rock::cnt::ContentStore;
using double_rock::cnt::Result;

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
struct Fixture {
    std::string root;
    std::string apps;
    std::string tmd;
    bool owns_root;
    Fixture() : owns_root(false) {
        char pattern[] = "/tmp/double-rock-cnt-XXXXXX";
        char* made = mkdtemp(pattern);
        if (made != NULL) {
            root = made;
            owns_root = true;
        } else {
            // Keep test diagnostics useful if the temporary directory cannot be created.
            root = "/tmp/double-rock-cnt-fallback";
        }
        apps = root + "/apps";
        mkdir(apps.c_str(), 0700);
        tmd = root + "/0001000577523945.tmd";
    }
    ~Fixture() {
        // Remove only files created by this fixture. Avoid spawning a shell from
        // the test destructor and keep cleanup compatible with -Werror builds.
        if (!owns_root) {
            return;
        }
        const std::string base_app = apps + "/00000000.app";
        const std::string dlc_app = apps + "/00000001.app";
        bool cleanup_ok = true;
        cleanup_ok = (std::remove(base_app.c_str()) == 0) && cleanup_ok;
        cleanup_ok = (std::remove(dlc_app.c_str()) == 0) && cleanup_ok;
        cleanup_ok = (std::remove(tmd.c_str()) == 0) && cleanup_ok;
        cleanup_ok = (rmdir(apps.c_str()) == 0) && cleanup_ok;
        cleanup_ok = (rmdir(root.c_str()) == 0) && cleanup_ok;
        if (!cleanup_ok) {
            std::cerr << "[WARN] temporary CNT fixture cleanup was incomplete\n";
        }
    }
    std::vector<unsigned char> make_tmd(unsigned count = 2) {
        const std::size_t payload = 0x140;
        const std::size_t records = payload + 0xA4;
        std::vector<unsigned char> b(records + count * 0x24, 0);
        put32(b, 0, 0x00010001);
        put64(b, payload + 0x4C, 0x0001000577523945ULL);
        put16(b, payload + 0x9C, 1);
        put16(b, payload + 0x9E, count);
        put16(b, payload + 0xA0, 0);
        for (unsigned i = 0; i < count; ++i) {
            const std::size_t row = records + i * 0x24;
            put32(b, row, i);
            put16(b, row + 4, i == 0 ? 0 : 7); // deliberately non-contiguous index
            put16(b, row + 6, i == 0 ? 0x0001 : 0x4001);
            put64(b, row + 8, i == 0 ? 4 : 5);
        }
        return b;
    }
    void write_tmd(const std::vector<unsigned char>& bytes) {
        std::ofstream out(tmd.c_str(), std::ios::binary);
        out.write(reinterpret_cast<const char*>(&bytes[0]), bytes.size());
    }
    void write_app(unsigned id, const std::string& data) {
        char name[32];
        std::snprintf(name, sizeof(name), "%08x.app", id);
        std::ofstream out((apps + "/" + name).c_str(), std::ios::binary);
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
    }
};
}

int main() {
    Fixture f;
    std::vector<unsigned char> tmd = f.make_tmd();
    f.write_tmd(tmd);
    f.write_app(0, "BASE");
    f.write_app(1, "DLC!!");

    ContentStore store;
    check(store.open(0, true, NULL) == Result::InvalidArgument,
          "open rejects a null output handle");
    check(store.mount(f.tmd, f.apps, 0x0001000577523945ULL) == Result::Ok,
          "mount parses the TMD and validates the expected title ID");
    check(store.mounted() && store.content_count() == 2,
          "mounted store exposes parsed content record count");
    check(store.find_by_index(7) != NULL && store.find_by_index(1) == NULL,
          "content is resolved by TMD index, not by record order");
    check(store.record_at(0) != NULL && store.record_at(1) != NULL &&
          store.record_at(2) == NULL,
          "ordinal record enumeration is bounded by TMD content count");

    ContentStore::Handle handle = 0;
    check(store.open(7, false, &handle) == Result::OptionalContentDisabled && handle == 0,
          "optional DLC records remain disabled unless explicitly enabled");
    check(store.open(0, false, &handle) == Result::Ok && handle != 0,
          "normal content opens without enabling DLC");
    std::uint64_t size = 0;
    check(store.content_size(handle, &size) == Result::Ok && size == 4,
          "content size comes from the validated TMD record");
    char buffer[8] = {};
    std::size_t got = 0;
    check(store.read(handle, 1, buffer, 3, &got) == Result::Ok &&
          got == 3 && std::memcmp(buffer, "ASE", 3) == 0,
          "bounded random-access read returns the requested bytes");
    check(store.read(handle, 3, buffer, sizeof(buffer), &got) == Result::Ok &&
          got == 1 && buffer[0] == 'E',
          "read at end of content is safely clipped to remaining bytes");
    check(store.read(handle, 5, buffer, 1, &got) == Result::OffsetOutOfRange,
          "read beyond content end is rejected");
    check(store.close(handle) == Result::Ok &&
          store.close(handle) == Result::InvalidHandle,
          "close releases a handle and rejects double close");

    check(store.open(7, true, &handle) == Result::Ok,
          "optional DLC content opens when explicitly enabled");
    check(store.read(handle, 0, buffer, 5, &got) == Result::Ok &&
          got == 5 && std::memcmp(buffer, "DLC!!", 5) == 0,
          "DLC content reads through its TMD content index");
    check(store.close(handle) == Result::Ok, "DLC content handle closes cleanly");

    check(store.mount(f.tmd, f.apps, 0x0001000157523945ULL) == Result::TitleIdMismatch,
          "mount rejects a TMD belonging to another title");
    check(store.mounted() && store.title_id() == 0x0001000577523945ULL,
          "failed remount preserves the previously mounted title");

    std::vector<unsigned char> bad = f.make_tmd();
    put16(bad, 0x140 + 0x9E, 0xFFFF);
    f.write_tmd(bad);
    check(store.mount(f.tmd, f.apps, 0) == Result::InvalidTmd,
          "mount rejects truncated TMD content tables");
    check(store.mounted(), "failed parse does not destroy existing mount");

    f.write_tmd(tmd);
    f.write_app(1, "BAD");
    check(store.open(7, true, &handle) == Result::ContentSizeMismatch,
          "open rejects content whose size differs from TMD metadata");
    f.write_app(1, "DLC!!");

    check(store.open(99, true, &handle) == Result::ContentNotFound,
          "unknown content index is reported as not found");
    store.unmount();
    check(!store.mounted() && store.open(0, true, &handle) == Result::NotMounted,
          "unmount clears metadata and prevents further opens");

    {
        std::vector<unsigned char> shared = f.make_tmd();
        shared[0x140 + 0xA4 + 6] = 0x80; // type 0x8001, shared normal content
        f.write_tmd(shared);
        ContentStore shared_store;
        ContentStore::Handle shared_handle = 0;
        check(shared_store.mount(f.tmd, f.apps, 0) == Result::Ok &&
              shared_store.open(0, false, &shared_handle) == Result::Ok &&
              shared_handle != 0,
              "shared (0x8001) base content opens like normal content");
    }

    std::cout << "\n" << failures << " failure(s)\n";
    return failures == 0 ? 0 : 1;
}

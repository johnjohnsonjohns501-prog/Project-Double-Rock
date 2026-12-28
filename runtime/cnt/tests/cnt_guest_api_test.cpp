#include "double_rock/cnt_guest_api.hpp"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>
#include <sys/stat.h>
#include <unistd.h>

using double_rock::cnt::ContentStore;
using double_rock::cnt::GuestCntApi;
using double_rock::cnt::GuestCntCall;
using double_rock::cnt::GuestMemoryAccess;
using double_rock::cnt::U8Archive;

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

std::vector<unsigned char> make_u8(bool include_root_file = false) {
    const std::size_t root = 0x20;
    const std::size_t node_count = include_root_file ? 4u : 3u;
    const std::string strings = include_root_file
        ? std::string("\0dir\0file.bin\0top.bin\0", 22)
        : std::string("\0dir\0file.bin\0", 14);
    const std::size_t header_size = node_count * 12 + strings.size();
    const std::size_t data_offset = include_root_file ? 0x80u : 0x60u;
    std::vector<unsigned char> b(data_offset + (include_root_file ? 7u : 4u), 0);
    put32(b, 0, 0x55AA382D);
    put32(b, 4, static_cast<unsigned>(root));
    put32(b, 8, static_cast<unsigned>(header_size));
    put32(b, 12, static_cast<unsigned>(data_offset));
    // Root directory node.
    put32(b, root, 0x01000000);
    put32(b, root + 4, 0);
    put32(b, root + 8, static_cast<unsigned>(node_count));
    // Child directory "dir".
    put32(b, root + 12, 0x01000001);
    put32(b, root + 16, 0);
    put32(b, root + 20, 3u);
    // File "dir/file.bin".
    put32(b, root + 24, 5u);
    put32(b, root + 28, static_cast<unsigned>(data_offset));
    put32(b, root + 32, 4u);
    if (include_root_file) {
        // Root-level file "top.bin" (the directory-enumeration test target).
        put32(b, root + 36, 14u);
        put32(b, root + 40, static_cast<unsigned>(data_offset + 4u));
        put32(b, root + 44, 3u);
    }
    std::memcpy(&b[root + node_count * 12], strings.data(), strings.size());
    std::memcpy(&b[data_offset], "DATA", 4);
    if (include_root_file)
        std::memcpy(&b[data_offset + 4u], "TOP", 3u);
    return b;
}

struct Fixture {
    std::string root;
    std::string apps;
    std::string tmd;
    bool owns_root;
    Fixture() : owns_root(false) {
        char pattern[] = "/tmp/double-rock-cnt-guest-XXXXXX";
        char* made = mkdtemp(pattern);
        if (made != NULL) { root = made; owns_root = true; }
        else root = "/tmp/double-rock-cnt-guest-fallback";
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
    void write_fixture() {
        const std::vector<unsigned char> app = make_u8(true);
        std::vector<unsigned char> b(0x140 + 0xA4 + 0x24, 0);
        put32(b, 0, 0x00010001);
        put64(b, 0x140 + 0x4C, 0x0001000577523945ULL);
        put16(b, 0x140 + 0x9E, 1);
        put32(b, 0x140 + 0xA4, 1); // content ID
        put16(b, 0x140 + 0xA8, 7); // sparse index used by this test
        put16(b, 0x140 + 0xAA, 0x4001); // optional DLC content
        put64(b, 0x140 + 0xAC, app.size());
        std::ofstream tmd_out(tmd.c_str(), std::ios::binary);
        tmd_out.write(reinterpret_cast<const char*>(&b[0]), b.size());
        std::ofstream app_out((apps + "/00000001.app").c_str(), std::ios::binary);
        app_out.write(reinterpret_cast<const char*>(&app[0]), app.size());
    }
};

struct GuestRam {
    static const std::uint32_t base = 0x1000;
    static const std::uint32_t mm9_table_base = 0x80383E70u;
    std::vector<unsigned char> bytes;
    std::vector<unsigned char> mm9_table;
    GuestRam() : bytes(0x1000, 0), mm9_table(0x7488u, 0u) {}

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
};}

int main() {
    Fixture fixture;
    fixture.write_fixture();

    U8Archive archive;
    std::string error;
    const std::vector<unsigned char> u8 = make_u8();
    check(archive.parse(u8, error), "U8 parser accepts a valid nested archive");
    std::uint64_t size = 0;
    check(archive.file_size("dir/file.bin", &size) && size == 4,
          "U8 parser indexes nested file paths and sizes");
    std::vector<U8Archive::DirectoryEntry> root_entries;
    U8Archive directory_archive;
    check(directory_archive.parse(make_u8(true), error) &&
          directory_archive.list_directory("", &root_entries) &&
          root_entries.size() == 2u && root_entries[0].name == "dir" &&
          root_entries[0].is_directory && root_entries[1].name == "top.bin" &&
          !root_entries[1].is_directory,
          "U8 directory listing returns immediate root files and directories");
    std::vector<U8Archive::DirectoryEntry> sub_entries;
    check(directory_archive.list_directory("dir", &sub_entries) &&
          sub_entries.size() == 1u && sub_entries[0].name == "file.bin" &&
          !sub_entries[0].is_directory,
          "U8 directory listing returns immediate nested files");
    check(!directory_archive.list_directory("missing", &sub_entries),
          "U8 directory listing rejects a path that is not an archive directory");
    char data[8] = {};
    std::size_t got = 0;
    check(archive.read_file("/dir/file.bin", 1, data, sizeof(data), &got, error) &&
          got == 3 && std::memcmp(data, "ATA", 3) == 0,
          "U8 member reads support leading slash and bounded random access");
    check(!archive.contains("../file.bin"), "U8 lookup rejects path traversal");

    // U8 producers sometimes place a relative subpath in one node name.
    std::vector<unsigned char> subpath_u8 = make_u8();
    const std::string subpath_strings("\0dir\0sub/file.bin\0", 19);
    const std::size_t subpath_strings_at = 0x20 + 3 * 12;
    std::fill(subpath_u8.begin() + subpath_strings_at,
              subpath_u8.begin() + subpath_strings_at + 14, 0);
    subpath_u8.resize(0x60 + 4, 0);
    std::copy(subpath_strings.begin(), subpath_strings.end(),
              subpath_u8.begin() + subpath_strings_at);
    put32(subpath_u8, 8, static_cast<unsigned>(3 * 12 + subpath_strings.size()));
    U8Archive subpath_archive;
    check(subpath_archive.parse(subpath_u8, error) &&
          subpath_archive.contains("dir/sub/file.bin"),
          "U8 parser accepts a safe relative subpath embedded in a node name");
    std::vector<unsigned char> traversal_u8 = make_u8();
    const std::string traversal_strings("\0dir\0../escape.bin\0", 20);
    const std::size_t traversal_strings_at = 0x20 + 3 * 12;
    std::fill(traversal_u8.begin() + traversal_strings_at,
              traversal_u8.begin() + traversal_strings_at + 14, 0);
    traversal_u8.resize(0x60 + 4, 0);
    std::copy(traversal_strings.begin(), traversal_strings.end(),
              traversal_u8.begin() + traversal_strings_at);
    put32(traversal_u8, 8, static_cast<unsigned>(3 * 12 + traversal_strings.size()));
    U8Archive traversal_archive;
    check(!traversal_archive.parse(traversal_u8, error),
          "U8 parser rejects traversal segments embedded in a node name");


    // Real-world node-name shapes: "." directories, "./" prefixes, doubled slashes.
    {
        auto make_named = [](const std::string& dir_name, const std::string& file_name) {
            std::string strings(1, '\0');
            const std::size_t dir_off = strings.size();
            strings += dir_name; strings.push_back('\0');
            const std::size_t file_off = strings.size();
            strings += file_name; strings.push_back('\0');
            const std::size_t root = 0x20, nodes = 3;
            const std::size_t header_size = nodes * 12 + strings.size();
            const std::size_t data_offset = ((root + header_size + 0x3F) / 0x40) * 0x40;
            std::vector<unsigned char> b(data_offset + 4, 0);
            put32(b, 0, 0x55AA382D);
            put32(b, 4, static_cast<unsigned>(root));
            put32(b, 8, static_cast<unsigned>(header_size));
            put32(b, 12, static_cast<unsigned>(data_offset));
            put32(b, root, 0x01000000); put32(b, root + 4, 0); put32(b, root + 8, nodes);
            put32(b, root + 12, 0x01000000u | static_cast<unsigned>(dir_off));
            put32(b, root + 16, 0); put32(b, root + 20, nodes);
            put32(b, root + 24, static_cast<unsigned>(file_off));
            put32(b, root + 28, static_cast<unsigned>(data_offset)); put32(b, root + 32, 4);
            std::memcpy(&b[root + nodes * 12], strings.data(), strings.size());
            std::memcpy(&b[data_offset], "DATA", 4);
            return b;
        };
        U8Archive a1;
        check(a1.parse(make_named(".", "file.bin"), error) && a1.contains("file.bin") && a1.file_count() == 1,
              "U8 parser treats a '.' directory node as an alias of its parent");
        U8Archive a2;
        check(a2.parse(make_named("./sub//dir/", "f.bin"), error) && a2.contains("sub/dir/f.bin"),
              "U8 parser drops '.' and empty components inside a node name");
        U8Archive a3;
        check(!a3.parse(make_named("dir", "a/../b"), error) && error.find("a/../b") != std::string::npos,
              "U8 parser rejects '..' and the error names the offending node name");
        U8Archive a4;
        check(!a4.parse(make_named("dir", "."), error), "U8 parser rejects a file node named '.'");
        U8Archive a5;
        check(!a5.parse(make_named("..", "f.bin"), error), "U8 parser rejects a '..' directory");
    }

    std::vector<unsigned char> bad = u8;
    put32(bad, 0, 0);
    check(!archive.parse(bad, error), "U8 parser rejects invalid archive magic");
    check(archive.contains("dir/file.bin"),
          "failed U8 reparse preserves the previous valid archive");

    ContentStore store;
    check(store.mount(fixture.tmd, fixture.apps, 0x0001000577523945ULL) ==
          double_rock::cnt::Result::Ok,
          "guest API fixture mounts an optional-content TMD");

    GuestRam ram;
    GuestMemoryAccess memory = {&ram, &GuestRam::read, &GuestRam::write};
    GuestCntApi api(store, memory);
    std::uint32_t gpr[32] = {};

    check(api.dispatch(GuestCntCall::Init, gpr, error) && gpr[3] == 0 && api.initialized(),
          "CNTInit initializes the guest compatibility layer");
    gpr[3] = 7; gpr[4] = GuestRam::base + 0x100; gpr[5] = GuestRam::base + 0x180;
    check(api.dispatch(GuestCntCall::InitHandle, gpr, error) && gpr[3] == 0 &&
          api.content_handle_count() == 1,
          "CNTInitHandle opens an optional DLC U8 archive via its TMD index");

    const char mode[] = ".";  // retail MM9 passes the root path "."
    GuestRam::write(&ram, GuestRam::base + 0x500, mode, sizeof(mode));
    const std::uint32_t directory = GuestRam::base + 0x600;
    const std::uint32_t dir_entry = GuestRam::base + 0x640;
    gpr[3] = GuestRam::base + 0x100;
    gpr[4] = GuestRam::base + 0x500;
    gpr[5] = directory;
    check(api.dispatch(GuestCntCall::OpenDir, gpr, error) && gpr[3] == 1u &&
          api.directory_handle_count() == 1u,
          "CNTOpenDir opens the U8 root directory for MM9 enumeration");
    gpr[3] = directory;
    gpr[4] = dir_entry;
    check(api.dispatch(GuestCntCall::ReadDir, gpr, error) && gpr[3] == 1u,
          "CNTReadDir returns the first directory entry");
    unsigned char entry_fields[8] = {};
    GuestRam::read(&ram, dir_entry + 8u, entry_fields, sizeof(entry_fields));
    check(entry_fields[0] == 0u && entry_fields[1] == 0u &&
          entry_fields[2] == 0u && entry_fields[3] == 1u &&
          entry_fields[4] == 0u && entry_fields[5] == 0u &&
          entry_fields[6] == 0u && entry_fields[7] == 0u,
          "CNTReadDir marks directory entries and leaves the name pointer null");
    gpr[3] = directory;
    gpr[4] = dir_entry;
    check(api.dispatch(GuestCntCall::ReadDir, gpr, error) && gpr[3] == 1u,
          "CNTReadDir returns the root-level file entry");
    GuestRam::read(&ram, dir_entry + 8u, entry_fields, sizeof(entry_fields));
    const std::uint32_t file_name_ptr =
        (static_cast<std::uint32_t>(entry_fields[4]) << 24u) |
        (static_cast<std::uint32_t>(entry_fields[5]) << 16u) |
        (static_cast<std::uint32_t>(entry_fields[6]) << 8u) |
        static_cast<std::uint32_t>(entry_fields[7]);
    char listed_name[8] = {};
    GuestRam::read(&ram, file_name_ptr, listed_name, sizeof(listed_name));
    check(entry_fields[0] == 0u && entry_fields[1] == 0u &&
          entry_fields[2] == 0u && entry_fields[3] == 0u &&
          file_name_ptr == 0x80383E70u + 0x2430u &&
          std::strcmp(listed_name, "top.bin") == 0,
          "CNTReadDir stores file names in MM9's retail filename table");
    gpr[3] = directory;
    gpr[4] = dir_entry;
    check(api.dispatch(GuestCntCall::ReadDir, gpr, error) && gpr[3] == 0u,
          "CNTReadDir returns zero at end of directory");
    gpr[3] = directory;
    check(api.dispatch(GuestCntCall::CloseDir, gpr, error) && gpr[3] == 1u &&
          api.directory_handle_count() == 0u,
          "CNTCloseDir releases the directory iterator");
    const char bad_mode[] = "no_such_dir";
    GuestRam::write(&ram, GuestRam::base + 0x500, bad_mode, sizeof(bad_mode));
    gpr[3] = GuestRam::base + 0x100;
    gpr[4] = GuestRam::base + 0x500;
    gpr[5] = directory;
    check(api.dispatch(GuestCntCall::OpenDir, gpr, error) && gpr[3] == 0u,
          "CNTOpenDir uses zero for retail-visible open failure");

    const char path[] = "dir/file.bin";
    GuestRam::write(&ram, GuestRam::base + 0x200, path, sizeof(path));
    gpr[3] = GuestRam::base + 0x100;
    gpr[4] = GuestRam::base + 0x200;
    gpr[5] = GuestRam::base + 0x300;
    check(api.dispatch(GuestCntCall::Open, gpr, error) && gpr[3] == 0 &&
          api.file_info_count() == 1,
          "CNTOpen resolves a filename inside the selected U8 content archive");

    gpr[3] = GuestRam::base + 0x300;
    check(api.dispatch(GuestCntCall::GetLength, gpr, error) && gpr[3] == 4,
          "CNTGetLength returns the member length");

    gpr[3] = GuestRam::base + 0x300;
    gpr[4] = GuestRam::base + 0x400;
    gpr[5] = 8;
    gpr[6] = 1;
    check(api.dispatch(GuestCntCall::Read, gpr, error) && gpr[3] == 3,
          "CNTRead returns the number of bytes copied and clips at EOF");
    char guest_data[4] = {};
    GuestRam::read(&ram, GuestRam::base + 0x400, guest_data, 3);
    check(std::memcmp(guest_data, "ATA", 3) == 0,
          "CNTRead transfers member bytes into big-endian guest memory callback");

    gpr[3] = GuestRam::base + 0x300;
    check(api.dispatch(GuestCntCall::Close, gpr, error) && gpr[3] == 0 &&
          api.file_info_count() == 0,
          "CNTClose releases the opaque guest file-info handle");
    gpr[3] = GuestRam::base + 0x300;
    check(api.dispatch(GuestCntCall::GetLength, gpr, error) && gpr[3] == 0,
          "CNTGetLength returns zero for a closed file-info handle");

    gpr[3] = GuestRam::base + 0x100;
    gpr[4] = GuestRam::base + 0x200;
    gpr[5] = GuestRam::base + 0x300;
    const char missing[] = "not-present.bin";
    GuestRam::write(&ram, GuestRam::base + 0x200, missing, sizeof(missing));
    check(api.dispatch(GuestCntCall::Open, gpr, error) &&
          static_cast<std::int32_t>(gpr[3]) < 0,
          "CNTOpen reports an absent archive member as a guest-visible error");

    std::cout << "\n" << failures << " failure(s)\n";
    return failures == 0 ? 0 : 1;
}

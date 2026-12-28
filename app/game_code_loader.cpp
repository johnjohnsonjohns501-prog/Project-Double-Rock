// Community release: the applications contain no game code. The code that
// tools/prepare_game.py translated from the user's own game is read here.
#include "game_code_loader.hpp"

#if DR_EXTERNAL_GAME

#include "double_rock/game_code_file.hpp"

#include <3ds.h>
#include <cstdio>
#include <cstring>
#include <malloc.h>
#include <vector>

namespace double_rock {
namespace app {
namespace {

constexpr std::size_t kPage = 4096u;
constexpr std::size_t kStep = 1024u * 1024u;
constexpr std::size_t kLargestCode = 48u * 1024u * 1024u;

// Kept for the life of the application: pages that stop being writable must
// never go back to the heap.
std::uint8_t* g_code = nullptr;
std::size_t g_capacity = 0u; // whole pages
std::vector<ppc::PrecompiledBlockDescriptor> g_blocks;
std::vector<std::uint32_t> g_no_link;
bool g_executable = false;

struct File {
    std::FILE* handle;
    ~File() { if (handle != nullptr) std::fclose(handle); }
};

// The processor may still hold instructions of an earlier program for the same
// memory. Only Luma3DS offers a call to forget them; its version tells it is there.
void ForgetOldInstructions() {
    s64 luma = 0;
    if (R_SUCCEEDED(svcGetSystemInfo(&luma, 0x10000, 0)) && luma != 0)
        __asm__ volatile("svc 0x94" ::: "r0", "r1", "r2", "r3", "r12", "lr", "cc", "memory");
}

bool Protect(std::uint32_t permissions, std::string& error) {
    Handle self = 0;
    Result result = svcDuplicateHandle(&self, CUR_PROCESS_HANDLE);
    if (R_SUCCEEDED(result)) {
        const u32 address = reinterpret_cast<u32>(g_code);
        // Written code must reach memory before it can be fetched as instructions.
        if ((permissions & MEMPERM_EXECUTE) != 0u)
            result = svcFlushProcessDataCache(self, address, g_capacity);
        if (R_SUCCEEDED(result))
            result = svcControlProcessMemory(self, address, 0, g_capacity, MEMOP_PROT,
                                             permissions);
        if (R_SUCCEEDED(result) && (permissions & MEMPERM_EXECUTE) != 0u)
            ForgetOldInstructions();
        svcCloseHandle(self);
    }
    if (R_SUCCEEDED(result)) return true;
    char text[96];
    std::snprintf(text, sizeof(text),
                  "The console refused to run the game code (%08lX). Update Luma3DS.",
                  static_cast<unsigned long>(result));
    error = text;
    return false;
}

} // namespace

void ReleaseGameCodeTables() noexcept {
    std::vector<ppc::PrecompiledBlockDescriptor>().swap(g_blocks);
}

bool LoadGameCode(const char* path, void (*progress)(unsigned percent),
                  generated::AotImage& image, std::string& error) {
    if (g_executable) {
        if (!Protect(MEMPERM_READ | MEMPERM_WRITE, error)) return false;
        g_executable = false;
    }
    File file{std::fopen(path, "rb")};
    if (file.handle == nullptr) {
        error = std::string("Missing on the SD card: ") + path;
        return false;
    }
    ppc::GameCodeHeader header{};
    const char* const unusable = "game.drcode is damaged. Make it again with prepare_game.";
    if (std::fread(&header, sizeof(header), 1, file.handle) != 1 ||
        std::memcmp(header.magic, ppc::kGameCodeMagic, sizeof(header.magic)) != 0) {
        error = unusable;
        return false;
    }
    if (header.abi != ppc::kGameCodeAbi) {
        error = "game.drcode was made by another version of Project Double Rock. "
                "Make it again with prepare_game.";
        return false;
    }
    if (header.block_count == 0u || header.block_count > 400000u ||
        header.no_link_count > 65536u || header.code_size == 0u ||
        (header.code_size & 3u) != 0u || header.code_size > kLargestCode) {
        error = unusable;
        return false;
    }

    if (g_code == nullptr) {
        const std::size_t capacity = (header.code_size + kPage - 1u) & ~(kPage - 1u);
        // One page more, so that no heap bookkeeping lies in a protected page.
        g_code = static_cast<std::uint8_t*>(memalign(kPage, capacity + kPage));
        if (g_code == nullptr) {
            error = "Not enough memory for the game code. This needs a New Nintendo 3DS.";
            return false;
        }
        g_capacity = capacity;
    }
    if (header.code_size > g_capacity) {
        error = "game.drcode changed. Close and start the application again.";
        return false;
    }

    std::uint32_t sum = ppc::kGameCodeChecksumStart;
    g_blocks.clear();
    g_blocks.reserve(header.block_count);
    std::vector<ppc::GameCodeBlock> part(4096u);
    std::uint64_t offset = 0u;
    for (std::uint32_t left = header.block_count; left != 0u;) {
        const std::size_t count = left < part.size() ? left : part.size();
        if (std::fread(part.data(), sizeof(part[0]), count, file.handle) != count) {
            error = unusable;
            return false;
        }
        sum = ppc::GameCodeChecksum(part.data(), count * sizeof(part[0]), sum);
        for (std::size_t i = 0; i < count; ++i) {
            const ppc::GameCodeBlock& block = part[i];
            if (offset + block.code_size > header.code_size) {
                error = unusable;
                return false;
            }
            g_blocks.push_back({block.guest_start,
                                static_cast<std::uint64_t>(block.guest_start) + block.guest_size,
                                static_cast<std::uint32_t>(offset), block.code_size,
                                block.instruction_count});
            offset += block.code_size;
        }
        left -= static_cast<std::uint32_t>(count);
    }
    g_no_link.resize(header.no_link_count);
    if (header.no_link_count != 0u &&
        std::fread(g_no_link.data(), 4u, header.no_link_count, file.handle) !=
            header.no_link_count) {
        error = unusable;
        return false;
    }
    sum = ppc::GameCodeChecksum(g_no_link.data(), g_no_link.size() * 4u, sum);
    for (std::size_t at = 0u; at < header.code_size; at += kStep) {
        const std::size_t bytes =
            header.code_size - at < kStep ? header.code_size - at : kStep;
        if (std::fread(g_code + at, 1, bytes, file.handle) != bytes) {
            error = unusable;
            return false;
        }
        sum = ppc::GameCodeChecksum(g_code + at, bytes, sum);
        if (progress != nullptr)
            progress(static_cast<unsigned>((at + bytes) * 100u / header.code_size));
    }
    if (offset != header.code_size || sum != header.checksum) {
        error = unusable;
        return false;
    }
    if (!Protect(MEMPERM_READ | MEMPERM_EXECUTE, error)) return false;
    g_executable = true;

    image.code_begin = g_code;
    image.code_end = g_code + header.code_size;
    image.blocks = g_blocks.data();
    image.block_count = g_blocks.size();
    image.code_size = header.code_size;
    image.dol_fingerprint = header.dol_fingerprint;
    image.entry_point = header.entry_point;
    image.linked = header.linked != 0u;
    image.no_link = g_no_link.data();
    image.no_link_count = g_no_link.size();
    return true;
}

} // namespace app
} // namespace double_rock

#endif // DR_EXTERNAL_GAME

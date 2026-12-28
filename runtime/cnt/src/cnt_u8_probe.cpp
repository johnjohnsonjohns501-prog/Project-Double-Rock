#include "double_rock/cnt_content_store.hpp"
#include "double_rock/u8_archive.hpp"

#include <cstdio>
#include <cstdlib>
#include <limits>
#include <vector>

using double_rock::cnt::ContentRecord;
using double_rock::cnt::ContentStore;
using double_rock::cnt::Result;
using double_rock::cnt::U8Archive;

namespace {
unsigned long long parse_title_id(const char* text, bool* ok) {
    if (ok != NULL) *ok = false;
    if (text == NULL || *text == '\0') return 0;
    char* end = NULL;
    const unsigned long long value = std::strtoull(text, &end, 16);
    if (end == text || *end != '\0') return 0;
    if (ok != NULL) *ok = true;
    return value;
}
const std::size_t kMaxArchiveBytes = 64u * 1024u * 1024u;
}

int main(int argc, char** argv) {
    if (argc != 4) {
        std::fprintf(stderr,
            "Usage: %s <tmd-path> <app-directory> <expected-title-id-hex>\n",
            argc > 0 ? argv[0] : "cnt_u8_probe");
        return 2;
    }
    bool valid_title_id = false;
    const unsigned long long expected = parse_title_id(argv[3], &valid_title_id);
    if (!valid_title_id) {
        std::fprintf(stderr, "Invalid expected title ID: %s\n", argv[3]);
        return 2;
    }

    ContentStore store;
    Result result = store.mount(argv[1], argv[2], expected);
    if (result != Result::Ok) {
        std::fprintf(stderr, "MOUNT_FAILED: %s\n", double_rock::cnt::result_name(result));
        return 1;
    }

    unsigned parsed = 0;
    unsigned failures = 0;
    unsigned optional = 0;
    std::printf("U8_MOUNTED title_id=%016llx contents=%lu\n",
        static_cast<unsigned long long>(store.title_id()),
        static_cast<unsigned long>(store.content_count()));

    for (std::size_t i = 0; i < store.content_count(); ++i) {
        const ContentRecord* record = store.record_at(i);
        if (record == NULL || record->type != 0x4001u) continue;
        ++optional;
        ContentStore::Handle handle = 0;
        result = store.open(record->index, true, &handle);
        if (result != Result::Ok) {
            ++failures;
            std::printf("U8 index=%u: OPEN_FAILED %s\n",
                static_cast<unsigned>(record->index),
                double_rock::cnt::result_name(result));
            continue;
        }
        std::uint64_t size = 0;
        result = store.content_size(handle, &size);
        if (result != Result::Ok || size < 0x20u || size > kMaxArchiveBytes ||
            size > std::numeric_limits<std::size_t>::max()) {
            store.close(handle);
            ++failures;
            std::printf("U8 index=%u: INVALID_SIZE %llu\n",
                static_cast<unsigned>(record->index),
                static_cast<unsigned long long>(size));
            continue;
        }
        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
        std::size_t got = 0;
        result = store.read(handle, 0u, &bytes[0], bytes.size(), &got);
        const Result close_result = store.close(handle);
        if (result != Result::Ok || close_result != Result::Ok || got != bytes.size()) {
            ++failures;
            std::printf("U8 index=%u: READ_OR_CLOSE_FAILED %s/%s bytes=%lu/%lu\n",
                static_cast<unsigned>(record->index),
                double_rock::cnt::result_name(result),
                double_rock::cnt::result_name(close_result),
                static_cast<unsigned long>(got),
                static_cast<unsigned long>(bytes.size()));
            continue;
        }
        U8Archive archive;
        std::string error;
        if (!archive.parse(bytes, error)) {
            ++failures;
            std::printf("U8 index=%u id=%08x: PARSE_FAILED %s\n",
                static_cast<unsigned>(record->index),
                static_cast<unsigned>(record->content_id), error.c_str());
            continue;
        }
        ++parsed;
        std::printf("U8 index=%u id=%08x size=%llu files=%lu: PARSE_OK\n",
            static_cast<unsigned>(record->index),
            static_cast<unsigned>(record->content_id),
            static_cast<unsigned long long>(size),
            static_cast<unsigned long>(archive.file_count()));
    }

    std::printf("U8_SUMMARY: parsed=%u optional=%u failures=%u\n",
        parsed, optional, failures);
    return optional != 0u && failures == 0u && parsed == optional ? 0 : 1;
}

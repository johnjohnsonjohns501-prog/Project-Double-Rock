#include "double_rock/cnt_content_store.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

using double_rock::cnt::ContentRecord;
using double_rock::cnt::ContentStore;
using double_rock::cnt::Result;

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

const char* type_name(unsigned type) {
    switch (type) {
        case 0x0001: return "normal";
        case 0x4001: return "DLC-optional";
        case 0x8001: return "shared";
        default: return "unknown";
    }
}
}

int main(int argc, char** argv) {
    if (argc != 4) {
        std::fprintf(stderr,
            "Usage: %s <tmd-path> <app-directory> <expected-title-id-hex>\n",
            argc > 0 ? argv[0] : "cnt_content_probe");
        return 2;
    }

    bool title_id_ok = false;
    const unsigned long long expected = parse_title_id(argv[3], &title_id_ok);
    if (!title_id_ok) {
        std::fprintf(stderr, "Invalid expected title ID: %s\n", argv[3]);
        return 2;
    }

    ContentStore store;
    Result result = store.mount(argv[1], argv[2], expected);
    if (result != Result::Ok) {
        std::fprintf(stderr, "MOUNT_FAILED: %s\n", double_rock::cnt::result_name(result));
        return 1;
    }

    std::printf("MOUNTED title_id=%016llx contents=%lu\n",
        static_cast<unsigned long long>(store.title_id()),
        static_cast<unsigned long>(store.content_count()));

    unsigned failures = 0;
    unsigned opened = 0;
    for (std::size_t i = 0; i < store.content_count(); ++i) {
        const ContentRecord* record = store.record_at(i);
        if (record == NULL) {
            ++failures;
            std::printf("CONTENT[%lu]: INVALID_RECORD\n", static_cast<unsigned long>(i));
            continue;
        }

        ContentStore::Handle handle = 0;
        result = store.open(record->index, true, &handle);
        if (result != Result::Ok) {
            ++failures;
            std::printf("CONTENT index=%u id=%08x type=%s: %s\n",
                static_cast<unsigned>(record->index),
                static_cast<unsigned>(record->content_id),
                type_name(record->type), double_rock::cnt::result_name(result));
            continue;
        }

        std::uint64_t size = 0;
        result = store.content_size(handle, &size);
        unsigned char sample[16];
        std::size_t got = 0;
        if (result == Result::Ok) {
            result = store.read(handle, 0, sample,
                size < sizeof(sample) ? static_cast<std::size_t>(size) : sizeof(sample), &got);
        }
        const Result close_result = store.close(handle);
        if (result != Result::Ok || close_result != Result::Ok) {
            ++failures;
            std::printf("CONTENT index=%u id=%08x: READ_OR_CLOSE_FAILED (%s/%s)\n",
                static_cast<unsigned>(record->index),
                static_cast<unsigned>(record->content_id),
                double_rock::cnt::result_name(result),
                double_rock::cnt::result_name(close_result));
            continue;
        }

        ++opened;
        std::printf("CONTENT index=%u id=%08x type=%s size=%llu: OPEN_READ_CLOSE_OK sample=%lu\n",
            static_cast<unsigned>(record->index),
            static_cast<unsigned>(record->content_id),
            type_name(record->type),
            static_cast<unsigned long long>(size),
            static_cast<unsigned long>(got));
    }

    std::printf("SUMMARY: opened=%u total=%lu failures=%u\n",
        opened, static_cast<unsigned long>(store.content_count()), failures);
    return failures == 0 && opened == store.content_count() ? 0 : 1;
}

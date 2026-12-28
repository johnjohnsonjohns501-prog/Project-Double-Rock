// In place of libctru's __system_allocateHeaps (a weak symbol). That one gives all
// memory left over to the ordinary heap when only the linear heap's size is set. An
// application with the game on the SD card is small, so that was 107.7 MB: more than
// the 96 MB that fit between 0x08000000 and 0x0E000000. The system refuses it and the
// application stops with svcBreak before main (docs/COOP-CRASH-REPORT.md).
#include <3ds.h>

extern "C" {
extern char* fake_heap_start;
extern char* fake_heap_end;
extern u32 __ctru_heap;
extern u32 __ctru_linear_heap;
extern u32 __ctru_heap_size;
extern u32 __ctru_linear_heap_size;
void mappableInit(u32 addrMin, u32 addrMax);

void __system_allocateHeaps(void)
{
    Handle limits = 0;
    if (R_FAILED(svcGetResourceLimit(&limits, CUR_PROCESS_HANDLE))) svcBreak(USERBREAK_PANIC);
    s64 most = 0, used = 0;
    ResourceLimitType kind = RESLIMIT_COMMIT;
    svcGetResourceLimitLimitValues(&most, limits, &kind, 1);
    svcGetResourceLimitCurrentValues(&used, limits, &kind, 1);
    svcCloseHandle(limits);

    constexpr u32 kHeapArea = OS_HEAP_AREA_END - OS_HEAP_AREA_BEGIN;
    const u32 left = static_cast<u32>(most - used) & ~0xFFFu;
    if (left <= __ctru_linear_heap_size) svcBreak(USERBREAK_PANIC);
    u32 heap = left - __ctru_linear_heap_size;
    if (heap > kHeapArea) heap = kHeapArea;
    __ctru_heap_size = heap;

    const MemPerm both = static_cast<MemPerm>(MEMPERM_READ | MEMPERM_WRITE);
    if (R_FAILED(svcControlMemory(&__ctru_heap, OS_HEAP_AREA_BEGIN, 0, heap, MEMOP_ALLOC, both)))
        svcBreak(USERBREAK_PANIC);
    if (R_FAILED(svcControlMemory(&__ctru_linear_heap, 0, 0, __ctru_linear_heap_size,
                                  MEMOP_ALLOC_LINEAR, both)))
        svcBreak(USERBREAK_PANIC);
    mappableInit(OS_MAP_AREA_BEGIN, OS_MAP_AREA_END);
    fake_heap_start = reinterpret_cast<char*>(__ctru_heap);
    fake_heap_end = fake_heap_start + heap;
}
}

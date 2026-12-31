// Heap of the host tests. It counts what is in use, can be made nearly full (g_heap.internalFree), hands out memory that is
// not zeroed, and keeps freed memory filled with 0xDD: a block used after it was freed crashes or fills the sound with garbage.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <mutex>
#define MALLOC_CAP_8BIT     (1u << 2)
#define MALLOC_CAP_SPIRAM   (1u << 10)
#define MALLOC_CAP_INTERNAL (1u << 11)

struct HostHeap { size_t blocks = 0, bytes = 0, internalFree = 100000; bool noPsram = false; };
inline HostHeap g_heap;
inline std::mutex g_heapLock;

inline void* heap_caps_malloc(size_t n, uint32_t caps) {
    std::lock_guard<std::mutex> lock(g_heapLock);
    if ((caps & MALLOC_CAP_INTERNAL) && n > g_heap.internalFree) return nullptr;
    if ((caps & MALLOC_CAP_SPIRAM) && g_heap.noPsram) return nullptr;
    uint64_t* p = (uint64_t*)malloc(n + 16);
    p[0] = n; p[1] = caps;
    memset(p + 2, 0xA5, n);
    g_heap.blocks++; g_heap.bytes += n;
    if (caps & MALLOC_CAP_INTERNAL) g_heap.internalFree -= n;
    return p + 2;
}
inline void heap_caps_free(void* m) {
    if (!m) return;
    std::lock_guard<std::mutex> lock(g_heapLock);
    uint64_t* p = (uint64_t*)m - 2;
    const size_t n = (size_t)p[0];
    if (p[1] == 0xDD) { printf("FAIL  heap: freed twice\n"); exit(1); }
    g_heap.blocks--; g_heap.bytes -= n;
    if (p[1] & MALLOC_CAP_INTERNAL) g_heap.internalFree += n;
    p[1] = 0xDD;
    memset(m, 0xDD, n);
}
inline size_t heap_caps_get_free_size(uint32_t) { return g_heap.internalFree; }
inline size_t heap_caps_get_largest_free_block(uint32_t) { return g_heap.internalFree; }

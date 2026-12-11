#pragma once
#include <stdlib.h>
#define MALLOC_CAP_INTERNAL 1
#define MALLOC_CAP_SPIRAM 2
#define MALLOC_CAP_8BIT 4
#define MALLOC_CAP_DMA 8
inline void* heap_caps_malloc(size_t n, int) { return malloc(n); }
inline void* heap_caps_calloc(size_t a, size_t b, int) { return calloc(a, b); }
inline void heap_caps_free(void* p) { free(p); }
inline size_t heap_caps_get_free_size(int) { return 0; }

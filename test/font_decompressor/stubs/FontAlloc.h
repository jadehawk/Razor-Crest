#pragma once

#include <cstdlib>
#include <cstdint>

inline size_t testFontAllocLimit = SIZE_MAX;

extern "C" {
inline void* fiFontMalloc(size_t size) { return size > testFontAllocLimit ? nullptr : std::malloc(size); }
inline void* fiFontRealloc(void* ptr, size_t size) { return std::realloc(ptr, size); }
inline void fiFontFree(void* ptr) { std::free(ptr); }
}

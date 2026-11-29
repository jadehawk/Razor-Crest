#pragma once
#include <cstddef>
#include <cstdint>
namespace fake { inline size_t heap=68000; inline uint32_t clock=0; }
inline uint32_t millis(){return fake::clock;}
struct HalMemory {
 struct Heap {size_t freeBytes, largestBlockBytes;};
 static Heap getDefaultHeap(){return {fake::heap,fake::heap};}
};

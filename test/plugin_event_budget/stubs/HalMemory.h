#pragma once
#include <cstddef>
namespace HalMemory {
struct HeapStats { size_t totalBytes, freeBytes, largestBlockBytes; };
inline HeapStats getInternalHeap() { return {1024*1024,1024*1024,1024*1024}; }
inline HeapStats getDefaultHeap() { return getInternalHeap(); }
inline HeapStats getPsramHeap() { return {}; }
}

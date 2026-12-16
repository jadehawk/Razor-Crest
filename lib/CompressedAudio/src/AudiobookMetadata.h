#pragma once
#include "CompressedAudio.h"
#include <string>
struct AudiobookMetadata {
  std::string title, author, narrator;
  uint64_t coverOffset=0;
  uint32_t coverBytes=0;
  enum class Cover { None, Jpeg, Png } cover=Cover::None;
  static AudiobookMetadata read(CompressedAudio::Format format, uint64_t size,
                                const CompressedAudio::ReadAt& source);
};

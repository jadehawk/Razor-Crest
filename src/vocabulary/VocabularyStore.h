#pragma once

#include <cstdint>
#include <optional>
#include <string>

struct VocabularyContext {
  std::string title;
  std::string author;
  std::string series;
  std::optional<float> seriesIndex;
  std::string chapter;
  uint16_t page = 0;
  uint16_t spine = 0;
  uint32_t startOffset = UINT32_MAX;
};

class VocabularyStore {
 public:
  static constexpr const char* FILE_PATH = "/vocabulary.jsonl";
  static constexpr const char* LEGACY_FILE_PATH = "/Vocabulary.txt";

  // Never replace an existing history; a rename preserves every record ID.
  template <typename StorageType>
  static bool migrateLegacyHistory(StorageType& storage) {
    return storage.exists(FILE_PATH) || !storage.exists(LEGACY_FILE_PATH) ||
           storage.rename(LEGACY_FILE_PATH, FILE_PATH);
  }

  // A failed export must never prevent a successful dictionary lookup.
  static bool append(const VocabularyContext& context, const std::string& word, const std::string& headword,
                     const std::string& definition, bool htmlDefinition);
};

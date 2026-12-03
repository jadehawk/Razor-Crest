#pragma once

#include "ReadingStatsLegacyImport.h"
#include "ReadingHistoryMigration.h"

namespace readingHistory {
// Called only after explicit confirmation, with the Dessen guest unloaded.
// The native history log is the permanent import receipt.
readingstats::legacy::ImportReport importLegacyHistory(readingstats::legacy::Source source,
                                                       ResolveDocument resolve);
}

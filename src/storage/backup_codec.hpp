#pragma once

#include "core/types.hpp"

#include <string>
#include <unordered_map>
#include <vector>

namespace weakkey::storage {

struct ImportResult {
  std::vector<core::SessionRecord> sessions;
  int totalParsed = 0;
  int invalidSkipped = 0;
  std::string errorMessage;
  bool ok() const { return errorMessage.empty(); }
};

class BackupCodec {
 public:
  static ImportResult parseBackupJson(const std::string& jsonText);

  static std::string exportBackupJson(const std::vector<core::SessionRecord>& sessions);

  static std::string exportSummaryJson(
      const core::AppSettings& settings,
      const std::vector<core::SessionRecord>& sessions,
      const std::unordered_map<std::string, core::SessionSummary>& summaries,
      const core::AggregateStats& aggregate,
      const core::ImpactModel& impact);

  static std::string exportKeystrokesCsv(const std::vector<core::SessionRecord>& sessions);
};

} // namespace weakkey::storage

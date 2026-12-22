#pragma once

#include "core/types.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace weakkey::storage {

enum class BackupErrorCode {
  None, FileReadFailure, InvalidJson, InvalidEnvelope, UnsupportedApp, UnsupportedVersion, SummaryFile,
  InvalidPreferences, NoValidSessions, FileTooLarge, TooManySessions, TooManyEvents,
  StorageFailure
};

struct BackupPreferences {
  std::optional<int> targetAcc;
  std::optional<int> sessionLen;
  std::optional<bool> paceOn;
  std::optional<core::KeyboardLayoutId> layout;
  std::optional<core::StatsRange> statsRange;
  std::optional<std::vector<std::string>> manualLetter;
  std::optional<std::vector<std::string>> manualBigram;

  std::optional<std::string> track, schemeId, activeBankId, freqMode, rubyLayout, hintMode, statsTab;
  std::string extraJson;

  static BackupPreferences fromSettings(const core::AppSettings& settings);
  void applyTo(core::AppSettings& settings) const;
  bool operator==(const BackupPreferences&) const = default;
};

struct BackupExtras {
  std::vector<core::WordBankRecord> wordBanks;
  std::vector<core::ClockWatermark> clockWatermarks;
  std::string extensionsJson;
};

struct V2CompatExport {
  int included = 0, excluded = 0, excludedZh = 0, excludedCustom = 0;
  int excludedSandbox = 0, excludedOther = 0;
  std::string payload;
};

struct ImportStatus {
  int totalParsed = 0;
  int invalidSkipped = 0;
  int unknownTracksSkipped = 0;
  BackupErrorCode errorCode = BackupErrorCode::None;
  std::string errorParam;
  std::optional<BackupPreferences> preferences;
  bool ok() const { return errorCode == BackupErrorCode::None; }
};

struct ImportResult : ImportStatus, BackupExtras {
  std::vector<core::SessionRecord> sessions;
  std::vector<core::SessionRecord> duplicates; // Classified against the winning row at commit.
};

class BackupCodec {
 public:
  static constexpr std::size_t kMaxFileBytes = 64 * 1024 * 1024;
  static constexpr std::size_t kMaxSessions = 10000;
  static constexpr std::size_t kMaxEventsPerSession = 25000;
  static constexpr std::size_t kMaxEvents = 500000;

  struct VolumeLimits {
    std::size_t sessions = kMaxSessions, events = kMaxEvents, bytes = kMaxFileBytes;
  };

  static ImportResult parseBackupJson(std::string_view jsonText);

  // Half-open index ranges that each fit one ordinary backup file. Short histories need one
  // range. Export every range with the same preferences and extras: volumes then restore in any
  // order and merge by session ID.
  static std::vector<std::pair<std::size_t, std::size_t>> planVolumes(
      const std::vector<core::SessionRecord>& sessions,
      const std::optional<BackupPreferences>& preferences,
      const BackupExtras& extras, const VolumeLimits& limits);
  static std::vector<std::pair<std::size_t, std::size_t>> planVolumes(
      const std::vector<core::SessionRecord>& sessions,
      const std::optional<BackupPreferences>& preferences = std::nullopt,
      const BackupExtras& extras = {}) {
    return planVolumes(sessions, preferences, extras, VolumeLimits());
  }

  static std::string exportBackupJson(
      const std::vector<core::SessionRecord>& sessions,
      const std::optional<BackupPreferences>& preferences = std::nullopt,
      const BackupExtras& extras = {});
  static V2CompatExport previewV2CompatExport(const std::vector<core::SessionRecord>& sessions);
  static V2CompatExport encodeV2CompatBackup(const std::vector<core::SessionRecord>& sessions);
  static std::string encodeWordBank(const core::WordBankRecord& bank);
  static core::WordBankRecord decodeWordBank(std::string_view json);

  static std::string exportSummaryJson(
      const core::AppSettings& settings,
      const std::vector<core::SessionRecord>& sessions,
      const std::unordered_map<std::string, core::SessionSummary>& summaries,
      const core::AggregateStats& aggregate,
      const core::ImpactModel& impact);

  static std::string exportKeystrokesCsv(const std::vector<core::SessionRecord>& sessions);
};

} // namespace weakkey::storage

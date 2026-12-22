#pragma once

#include "storage/backup_codec.hpp"

#include <functional>
#include <string>
#include <vector>

namespace weakkey::storage {

// Repository Pattern: abstracts persistence away from UI and core engines
class ISessionRepository {
 public:
  // Called inside the insertion transaction with the existing and incoming row.
  using DuplicateHandler = std::function<void(const core::SessionRecord&, const core::SessionRecord&)>;

  virtual ~ISessionRepository() = default;

  virtual std::vector<core::SessionRecord> loadAllSessions() = 0;
  virtual void saveSession(const core::SessionRecord& session) = 0;
  virtual std::vector<std::string> insertSessions(
      const std::vector<core::SessionRecord>& sessions, const DuplicateHandler& onDuplicate = {}) = 0;
  int saveSessions(const std::vector<core::SessionRecord>& sessions) {
    return static_cast<int>(insertSessions(sessions).size());
  }
  virtual std::vector<std::string> insertBackup(const std::vector<core::SessionRecord>& sessions,
      const BackupExtras& extras, const DuplicateHandler& onDuplicate = {}) = 0;
  virtual BackupExtras loadBackupExtras() = 0;
  virtual bool deleteWordBank(const std::string& id, const std::string& hash) = 0;
  virtual void saveDerivedCache(const std::string& scope, int version, const std::string& data) = 0;
  virtual std::optional<std::string> loadDerivedCache(const std::string& scope, int version) = 0;
  virtual void clearSessions() = 0;
  virtual void clearAllPracticeData() = 0;
  virtual void clearDerivedCache() = 0;
  virtual void saveWordBank(const core::WordBankRecord& bank) = 0;
  std::vector<core::WordBankRecord> loadWordBanks() { return loadBackupExtras().wordBanks; }
  virtual bool deleteSession(const std::string& sessionId) = 0;

  virtual core::AppSettings loadSettings() = 0;
  virtual void saveSettings(const core::AppSettings& settings) = 0;
};

// Lightweight in-memory repository for unit testing
class InMemorySessionRepository final : public ISessionRepository {
 public:
  std::vector<core::SessionRecord> loadAllSessions() override;
  void saveSession(const core::SessionRecord& session) override;
  std::vector<std::string> insertSessions(
      const std::vector<core::SessionRecord>& sessions, const DuplicateHandler& onDuplicate = {}) override;
  std::vector<std::string> insertBackup(const std::vector<core::SessionRecord>& sessions,
      const BackupExtras& extras, const DuplicateHandler& onDuplicate = {}) override;
  BackupExtras loadBackupExtras() override;
  void saveWordBank(const core::WordBankRecord& bank) override;
  bool deleteWordBank(const std::string& id, const std::string& hash) override;
  void saveDerivedCache(const std::string& scope, int version, const std::string& data) override;
  std::optional<std::string> loadDerivedCache(const std::string& scope, int version) override;
  void clearSessions() override;
  void clearAllPracticeData() override;
  void clearDerivedCache() override;
  bool deleteSession(const std::string& sessionId) override;

  core::AppSettings loadSettings() override;
  void saveSettings(const core::AppSettings& settings) override;

 private:
  std::vector<core::SessionRecord> sessions_;
  core::AppSettings settings_;
  BackupExtras extras_;
  std::map<std::pair<std::string, int>, std::string> cache_;
};

} // namespace weakkey::storage

#pragma once

#include "storage/session_repository.hpp"

#include <memory>
#include <string>

namespace weakkey::storage {

class SqliteDb;

// The caller owns a fresh, private staging directory and removes it on failure.
void backupSqliteFile(const std::string& sourcePath, const std::string& stagingPath);

class SqliteSessionRepository final : public ISessionRepository {
 public:
  explicit SqliteSessionRepository(const std::string& dbPath);
  ~SqliteSessionRepository() override;

  SqliteSessionRepository(const SqliteSessionRepository&) = delete;
  SqliteSessionRepository& operator=(const SqliteSessionRepository&) = delete;

  std::vector<core::SessionRecord> loadAllSessions() override;
  void saveSession(const core::SessionRecord& session) override;
  std::vector<std::string> insertSessions(
      const std::vector<core::SessionRecord>& sessions, const DuplicateHandler& onDuplicate = {}) override;
  bool deleteSession(const std::string& sessionId) override;

  core::AppSettings loadSettings() override;
  void saveSettings(const core::AppSettings& settings) override;

  const std::string& dbPath() const { return dbPath_; }

 private:
  void initializeSchema();

  std::string dbPath_;
  std::unique_ptr<SqliteDb> db_;
};

} // namespace weakkey::storage

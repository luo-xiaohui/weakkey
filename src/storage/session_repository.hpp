#pragma once

#include "core/types.hpp"

#include <optional>
#include <string>
#include <vector>

namespace weakkey::storage {

// Repository Pattern: abstracts persistence away from UI and core engines
class ISessionRepository {
 public:
  virtual ~ISessionRepository() = default;

  virtual std::vector<core::SessionRecord> loadAllSessions() = 0;
  virtual void saveSession(const core::SessionRecord& session) = 0;
  virtual int saveSessions(const std::vector<core::SessionRecord>& sessions) = 0;
  virtual bool deleteSession(const std::string& sessionId) = 0;

  virtual core::AppSettings loadSettings() = 0;
  virtual void saveSettings(const core::AppSettings& settings) = 0;
};

// Lightweight in-memory repository for unit testing
class InMemorySessionRepository final : public ISessionRepository {
 public:
  std::vector<core::SessionRecord> loadAllSessions() override;
  void saveSession(const core::SessionRecord& session) override;
  int saveSessions(const std::vector<core::SessionRecord>& sessions) override;
  bool deleteSession(const std::string& sessionId) override;

  core::AppSettings loadSettings() override;
  void saveSettings(const core::AppSettings& settings) override;

 private:
  std::vector<core::SessionRecord> sessions_;
  core::AppSettings settings_;
};

} // namespace weakkey::storage

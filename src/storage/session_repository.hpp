#pragma once

#include "core/types.hpp"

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
  bool deleteSession(const std::string& sessionId) override;

  core::AppSettings loadSettings() override;
  void saveSettings(const core::AppSettings& settings) override;

 private:
  std::vector<core::SessionRecord> sessions_;
  core::AppSettings settings_;
};

} // namespace weakkey::storage

#include "storage/import_service.hpp"

#include <array>
#include <fstream>
#include <iterator>
#include <utility>

namespace weakkey::storage {

ImportReport ImportService::importFile(ISessionRepository& repo, const std::filesystem::path& path) {
  std::ifstream input(path, std::ios::binary);
  std::string text;
  std::array<char, 65536> buffer;
  while (input) {
    input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
    const auto count = static_cast<std::size_t>(input.gcount());
    if (text.size() + count > BackupCodec::kMaxFileBytes) {
      ImportReport report;
      report.errorCode = BackupErrorCode::FileTooLarge;
      report.errorParam = std::to_string(BackupCodec::kMaxFileBytes);
      return report;
    }
    text.append(buffer.data(), count);
  }
  if (input.bad() || !input.eof()) {
    ImportReport report;
    report.errorCode = BackupErrorCode::FileReadFailure;
    return report;
  }
  return importJson(repo, text);
}

ImportReport ImportService::importJson(ISessionRepository& repo, std::string_view jsonText) {
  return importParsed(repo, BackupCodec::parseBackupJson(jsonText));
}

ImportReport ImportService::importParsed(ISessionRepository& repo, ImportResult parsed) {
  ImportReport report;
  static_cast<ImportStatus&>(report) = std::move(static_cast<ImportStatus&>(parsed));
  if (!report.ok()) return report;

  try {
    // Let the repository's unique-key check handle both stored and same-file IDs.
    // Publish counts only after the complete batch commits.
    parsed.sessions.insert(parsed.sessions.end(), std::make_move_iterator(parsed.duplicates.begin()),
                           std::make_move_iterator(parsed.duplicates.end()));
    int identical = 0, conflicts = 0;
    report.insertedIds = repo.insertBackup(parsed.sessions, parsed, [&](const auto& existing, const auto& incoming) {
      if (existing == incoming) ++identical;
      else ++conflicts;
    });
    report.identicalSkipped = identical;
    report.conflicts = conflicts;
  } catch (const std::exception& e) {
    report.errorCode = BackupErrorCode::StorageFailure;
    report.errorParam = e.what();
  }
  return report;
}

} // namespace weakkey::storage

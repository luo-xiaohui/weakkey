#pragma once

#include "storage/backup_codec.hpp"
#include "storage/session_repository.hpp"

#include <filesystem>

namespace weakkey::storage {

struct ImportReport : ImportStatus {
  std::vector<std::string> insertedIds;
  int identicalSkipped = 0;
  int conflicts = 0;
};

class ImportService {
 public:
  static ImportReport importFile(ISessionRepository& repo, const std::filesystem::path& path);
  static ImportReport importJson(ISessionRepository& repo, std::string_view jsonText);
  static ImportReport importParsed(ISessionRepository& repo, ImportResult parsed);
};

} // namespace weakkey::storage

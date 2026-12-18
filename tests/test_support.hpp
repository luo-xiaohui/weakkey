#pragma once

#include "storage/backup_codec.hpp"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <stdexcept>
#include <string>

namespace weakkey::test {

inline void require(bool passed, const char* message) {
  if (!passed) throw std::runtime_error(message);
}

inline std::string readFile(const std::string& relative) {
  std::ifstream input(std::filesystem::path(u8"" WEAKKEY_SOURCE_DIR) / relative, std::ios::binary);
  require(input.good(), "cannot open public test data");
  return {std::istreambuf_iterator<char>(input), {}};
}

struct TestDirectory {
  std::filesystem::path path;
  TestDirectory() {
    std::random_device random;
    for (int attempt = 0; attempt < 10; ++attempt) {
      path = "weakkey-v2-" + std::to_string(random());
      if (std::filesystem::create_directory(path)) return;
    }
    throw std::runtime_error("cannot create test directory");
  }
  ~TestDirectory() {
    std::error_code ignored;
    std::filesystem::remove_all(path, ignored);
  }
};

} // namespace weakkey::test

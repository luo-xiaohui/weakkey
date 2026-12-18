#pragma once

#include "core/types.hpp"

#include <optional>
#include <string>
#include <vector>

namespace weakkey::core {

enum class KeyboardPlatform { MacOS, Windows };

struct KeyCapSpec {
  std::string label;     // e.g. "a", " ", "delete", "shift"
  double widthWeight = 1.0;
  bool printable = false;
  bool homeRow = false;
  char code = '\0';      // printable char when printable==true
};

class KeyboardLayout {
 public:
  static std::string fingerName(char key);
  static std::string handName(char key); // "左手", "右手", "拇指", or ""
  static bool areAdjacent(char a, char b);
  static BigramCategory bigramCategory(char a, char b);
  static ErrorKind classifyError(const std::string& text, int pos, char typed);
  static std::string relationDescription(char target, char typed,
                                         const std::optional<ConfusionMeta>& meta = std::nullopt);
  static std::string visibleChar(char c);
  static std::string encodeChar(char c); // "space", "backspace", or single char
  static std::string wordAt(const std::string& text, int pos);

  static KeyboardPlatform defaultPlatform();
  static const std::vector<std::vector<KeyCapSpec>>& ansiRows(KeyboardPlatform platform = defaultPlatform());
};

} // namespace weakkey::core

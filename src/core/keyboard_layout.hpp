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

struct KeyPosition {
  int row;
  int column;
  std::optional<Finger> finger;
  std::optional<Hand> hand;
};

class KeyboardLayout {
 public:
  static std::optional<KeyPosition> position(char32_t key, KeyboardLayoutId layout = KeyboardLayoutId::QwertyUs);
  static std::optional<Finger> finger(char32_t key, KeyboardLayoutId layout = KeyboardLayoutId::QwertyUs);
  static std::optional<Hand> hand(char32_t key, KeyboardLayoutId layout = KeyboardLayoutId::QwertyUs);
  static bool areAdjacent(char32_t a, char32_t b, KeyboardLayoutId layout = KeyboardLayoutId::QwertyUs);
  static BigramCategory bigramCategory(char a, char b, KeyboardLayoutId layout = KeyboardLayoutId::QwertyUs);
  static ErrorKind classifyError(std::string_view text, int pos, char32_t typed,
                                 KeyboardLayoutId layout = KeyboardLayoutId::QwertyUs);
  static KeyRelation relation(char32_t a, char32_t b, KeyboardLayoutId layout = KeyboardLayoutId::QwertyUs);
  static std::string encodeChar(char32_t c);
  static std::string wordAt(const std::string& text, int pos);

  static KeyboardPlatform defaultPlatform();
  static const std::vector<std::vector<KeyCapSpec>>& ansiRows(
      KeyboardPlatform platform = defaultPlatform(), KeyboardLayoutId layout = KeyboardLayoutId::QwertyUs);
};

} // namespace weakkey::core

namespace weakkey::core {
int physicalLeaf(char a, char b, KeyboardLayoutId layout);
constexpr int leafCategory(int leaf) {
  return leaf == 0 ? 0 : leaf < 4 ? 1 : leaf < 10 ? 2 : 3;
}
}

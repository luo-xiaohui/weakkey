#include "core/keyboard_layout.hpp"

#include <array>
#include <cstdlib>
#include <string_view>
#include <utility>

namespace weakkey::core {
namespace {

using namespace std::literals;

struct FingerGroup {
  std::string_view keys;
  std::string_view finger;
  std::string_view hand;
};

constexpr std::array kFingers{
    FingerGroup{"`1qaz", "左手小指", "左手"}, FingerGroup{"2wsx", "左手无名指", "左手"},
    FingerGroup{"3edc", "左手中指", "左手"}, FingerGroup{"45rtfgvb", "左手食指", "左手"},
    FingerGroup{"67yuhjnm", "右手食指", "右手"}, FingerGroup{"8ik,", "右手中指", "右手"},
    FingerGroup{"9ol.", "右手无名指", "右手"}, FingerGroup{"0-=p[]\\;'/", "右手小指", "右手"},
    FingerGroup{" ", "拇指", "拇指"},
};

const FingerGroup* fingerOf(char key) {
  for (const auto& group : kFingers) {
    if (group.keys.find(key) != std::string_view::npos) return &group;
  }
  return nullptr;
}

struct ErrorDescription {
  std::string_view id;
  std::string_view name;
  std::string_view tip;
};

constexpr std::array kErrors{
    ErrorDescription{"ahead", "抢打了下一个字母", "手指顺序没对齐：后一个字母先落下了。放慢、按节奏一个一个打。"},
    ErrorDescription{"repeat", "重复了上一个字母", "上一个键又按了一次，常见于连打相同节奏时。"},
    ErrorDescription{"samefinger", "同一手指按错排", "同一根手指负责的上下排键按错，比如 o 和 l。练这根手指的伸缩。"},
    ErrorDescription{"adjacent", "按到旁边的键", "按到了旁边的键，键位不够准。"},
    ErrorDescription{"samehand", "同一只手按错手指", "同一只手但用错了手指。"},
    ErrorDescription{"crosshand", "左右手混淆", "另一只手的键先按了，常见于两手交替的组合。"},
    ErrorDescription{"other", "其他", "不属于以上几类。"},
};

} // namespace

std::string modeToString(Mode mode) {
  constexpr std::array names{"letter"sv, "bigram"sv, "test"sv};
  return std::string(names.at(static_cast<std::size_t>(mode)));
}

Mode modeFromString(const std::string& raw) {
  if (raw == "test") return Mode::Test;
  if (raw == "bigram" || raw == "practice") return Mode::Bigram;
  return Mode::Letter;
}

std::string modeDisplayName(Mode mode) {
  constexpr std::array names{"字母练习"sv, "组合练习"sv, "标准测试"sv};
  return std::string(names.at(static_cast<std::size_t>(mode)));
}

std::string categoryToString(BigramCategory cat) {
  constexpr std::array names{"same"sv, "finger"sv, "hand"sv, "alt"sv};
  return std::string(names.at(static_cast<std::size_t>(cat)));
}

std::string categoryDisplayName(BigramCategory cat) {
  constexpr std::array names{"同键"sv, "同指"sv, "同手"sv, "交替"sv};
  return std::string(names.at(static_cast<std::size_t>(cat)));
}

std::string errorKindToString(ErrorKind kind) {
  return std::string(kErrors.at(static_cast<std::size_t>(kind)).id);
}

std::string errorKindDisplayName(ErrorKind kind) {
  return std::string(kErrors.at(static_cast<std::size_t>(kind)).name);
}

std::string errorKindTip(ErrorKind kind) {
  return std::string(kErrors.at(static_cast<std::size_t>(kind)).tip);
}

std::string KeyboardLayout::fingerName(char key) {
  const auto* group = fingerOf(key);
  return group ? std::string(group->finger) : "";
}

std::string KeyboardLayout::handName(char key) {
  const auto* group = fingerOf(key);
  return group ? std::string(group->hand) : "";
}

bool KeyboardLayout::areAdjacent(char a, char b) {
  constexpr std::array rows{"qwertyuiop"sv, "asdfghjkl;"sv, "zxcvbnm,./"sv};
  if (a == b) return false;
  for (int row = 0; row < static_cast<int>(rows.size()); ++row) {
    const auto col = rows[static_cast<std::size_t>(row)].find(a);
    if (col == std::string_view::npos) continue;
    for (int other = row - 1; other <= row + 1; ++other) {
      if (other < 0 || other >= static_cast<int>(rows.size())) continue;
      const auto otherCol = rows[static_cast<std::size_t>(other)].find(b);
      if (otherCol != std::string_view::npos &&
          std::abs(static_cast<int>(col) - static_cast<int>(otherCol)) <= 1) return true;
    }
    break;
  }
  return false;
}

BigramCategory KeyboardLayout::bigramCategory(char a, char b) {
  if (a == b) return BigramCategory::SameKey;
  const auto* first = fingerOf(a);
  const auto* second = fingerOf(b);
  if (!first || !second) return BigramCategory::Alternate;
  if (first == second) return BigramCategory::SameFinger;
  return first->hand == second->hand ? BigramCategory::SameHand : BigramCategory::Alternate;
}

ErrorKind KeyboardLayout::classifyError(const std::string& text, int pos, char typed) {
  if (pos < 0 || static_cast<std::size_t>(pos) >= text.size()) return ErrorKind::Other;
  const auto index = static_cast<std::size_t>(pos);
  if (index + 1 < text.size() && typed == text[index + 1]) return ErrorKind::Ahead;
  if (index > 0 && typed == text[index - 1]) return ErrorKind::Repeat;
  const char target = text[index];
  const auto* first = fingerOf(target);
  const auto* second = fingerOf(typed);
  if (!first || !second) return ErrorKind::Other;
  if (first == second) return ErrorKind::SameFinger;
  if (areAdjacent(target, typed)) return ErrorKind::Adjacent;
  return first->hand == second->hand ? ErrorKind::SameHand : ErrorKind::CrossHand;
}

std::string KeyboardLayout::relationDescription(char target, char typed,
                                                const std::optional<ConfusionMeta>& meta) {
  std::string relation;
  const auto* first = fingerOf(target);
  const auto* second = fingerOf(typed);
  if (target == ' ' || typed == ' ') relation = "空格节奏";
  else if (first && second) {
    if (first == second) relation = "同一手指";
    else relation = first->hand == second->hand ? "同一只手" : "左右手混淆";
  }
  if (meta && meta->n > 0 && static_cast<double>(meta->ahead) / meta->n >= 0.5) {
    relation += relation.empty() ? "抢打" : " · 多为抢打";
  }
  return relation;
}

std::string KeyboardLayout::visibleChar(char c) {
  if (c == ' ') return "空格";
  if (c == '\b') return "回删";
  return c ? std::string(1, c) : "";
}

std::string KeyboardLayout::encodeChar(char c) {
  if (c == ' ') return "space";
  if (c == '\b') return "backspace";
  return c ? std::string(1, c) : "";
}

std::string KeyboardLayout::wordAt(const std::string& text, int pos) {
  if (pos < 0 || static_cast<std::size_t>(pos) > text.size()) return "空格";
  auto first = static_cast<std::size_t>(pos);
  auto last = first;
  while (first > 0 && text[first - 1] != ' ') --first;
  while (last < text.size() && text[last] != ' ') ++last;
  return last > first ? text.substr(first, last - first) : "空格";
}

KeyboardPlatform KeyboardLayout::defaultPlatform() {
#ifdef _WIN32
  return KeyboardPlatform::Windows;
#else
  return KeyboardPlatform::MacOS;
#endif
}

const std::vector<std::vector<KeyCapSpec>>& KeyboardLayout::ansiRows(KeyboardPlatform platform) {
  static const auto macRows = [] {
    using Row = std::vector<KeyCapSpec>;
    const auto append = [](Row& row, std::string_view keys) {
      for (char key : keys) {
        row.push_back({std::string(1, key), 1.0, true, "asdfjkl;"sv.find(key) != std::string_view::npos, key});
      }
    };
    std::vector<Row> result(5);
    append(result[0], "`1234567890-=");
    result[0].push_back({"delete", 1.5});
    result[1].push_back({"tab", 1.5});
    append(result[1], "qwertyuiop[]\\");
    result[2].push_back({"caps lock", 1.8});
    append(result[2], "asdfghjkl;'");
    result[2].push_back({"return", 1.8});
    result[3].push_back({"shift", 2.3});
    append(result[3], "zxcvbnm,./");
    result[3].push_back({"shift", 2.3});
    result[4] = {{"fn"}, {"⌃"}, {"⌥"}, {"⌘", 1.25}, {" ", 5.2, true, false, ' '},
                 {"⌘", 1.25}, {"⌥"}, {"←"}, {"↑↓"}, {"→"}};
    return result;
  }();
  static const auto windowsRows = [] {
    auto result = macRows;
    result[0].back().label = "Backspace";
    result[1].front().label = "Tab";
    result[2].front().label = "Caps";
    result[2].back().label = "Enter";
    result[3].front().label = result[3].back().label = "Shift";
    result[4] = {{"Ctrl", 1.5}, {"Win", 1.25}, {"Alt", 1.25}, {"Space", 6.5, true, false, ' '},
                 {"Alt", 1.25}, {"Fn", 1.25}, {"Ctrl", 1.5}};
    return result;
  }();
  return platform == KeyboardPlatform::Windows ? windowsRows : macRows;
}

} // namespace weakkey::core

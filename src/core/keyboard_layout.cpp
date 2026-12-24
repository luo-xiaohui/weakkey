#include "core/keyboard_layout.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <string_view>
#include <utility>

namespace weakkey::core {
namespace {

using namespace std::literals;

constexpr std::array modes{"letter"sv, "bigram"sv, "test"sv, "custom"sv, "affix"sv};
constexpr std::array layouts{"qwerty"sv, "colemak"sv, "colemak-dh"sv, "dvorak"sv};
constexpr std::array ranges{"all"sv, "today"sv, "last_7_days"sv, "last_30_days"sv,
                            "last_10_sessions"sv, "last_30_sessions"sv};

template<class T, std::size_t N>
std::optional<T> parse(const std::array<std::string_view, N>& names, std::string_view raw) {
  for (std::size_t i = 0; i < N; ++i) {
    if (names[i] == raw) return static_cast<T>(i);
  }
  return std::nullopt;
}

using Rows = std::array<std::string_view, 4>;
constexpr std::array kMaps{
    Rows{"`1234567890-=", "qwertyuiop[]\\", "asdfghjkl;'", "zxcvbnm,./"},
    Rows{"`1234567890-=", "qwfpgjluy;[]\\", "arstdhneio'", "zxcvbkm,./"},
    Rows{"`1234567890-=", "qwfpbjluy;[]\\", "arstgmneio'", "xcdvzkh,./"},
    Rows{"`1234567890[]", "',.pyfgcrl/=\\", "aoeuidhtns-", ";qjkxbmwvz"},
};

char unshift(char32_t key) {
  if (key >= U'A' && key <= U'Z') return static_cast<char>(key + 32);
  constexpr auto shifted = "~!@#$%^&*()_+{}|:\"<>?"sv;
  constexpr auto plain = "`1234567890-=[]\\;',./"sv;
  if (key > 127) return 0;
  const auto index = shifted.find(static_cast<char>(key));
  return index == shifted.npos ? static_cast<char>(key) : plain[index];
}

bool adjacent(const KeyPosition& a, const KeyPosition& b) {
  if (a.row == 4 || b.row == 4 || std::abs(a.row - b.row) > 1) return false;
  // ANSI row offsets measured in quarter key widths.
  constexpr int offsets[] = {0, 6, 7, 9};
  const auto dx = std::abs(4 * (a.column - b.column) + offsets[a.row] - offsets[b.row]);
  return a.row == b.row ? dx == 4 : dx <= 4;
}

using KeyCaps = std::vector<std::vector<KeyCapSpec>>;
KeyCaps makeRows(KeyboardPlatform platform, std::size_t layout) {
  const bool windows = platform == KeyboardPlatform::Windows;
  KeyCaps result(5);
  const auto append = [&](std::size_t row) {
    const auto keys = kMaps[layout][row];
    for (std::size_t col = 0; col < keys.size(); ++col) {
      const bool home = row == 2 && (col < 4 || (col >= 6 && col <= 9));
      result[row].push_back({std::string(1, keys[col]), 1.0, true, home, keys[col]});
    }
  };
  append(0);
  result[0].push_back({windows ? "Backspace" : "delete", 1.5});
  result[1].push_back({windows ? "Tab" : "tab", 1.5});
  append(1);
  result[2].push_back({windows ? "Caps" : "caps lock", 1.8});
  append(2);
  result[2].push_back({windows ? "Enter" : "return", 1.8});
  result[3].push_back({windows ? "Shift" : "shift", 2.3});
  append(3);
  result[3].push_back({windows ? "Shift" : "shift", 2.3});
  if (windows) {
    result[4] = {{"Ctrl", 1.5}, {"Win", 1.25}, {"Alt", 1.25}, {"Space", 6.5, true, false, ' '},
                 {"Alt", 1.25}, {"Fn", 1.25}, {"Ctrl", 1.5}};
  } else {
    result[4] = {{"fn"}, {"⌃"}, {"⌥"}, {"⌘", 1.25}, {" ", 5.2, true, false, ' '},
                 {"⌘", 1.25}, {"⌥"}, {"←"}, {"↑↓"}, {"→"}};
  }
  return result;
}

} // namespace

std::string modeToString(Mode mode) { return std::string(modes.at(static_cast<std::size_t>(mode))); }
std::optional<Mode> tryParseMode(std::string_view raw) {
  if (raw == "practice") return Mode::Bigram;
  return parse<Mode>(modes, raw);
}

std::string layoutToString(KeyboardLayoutId layout) {
  return std::string(layouts.at(static_cast<std::size_t>(layout)));
}
std::optional<KeyboardLayoutId> tryParseLayout(std::string_view raw) {
  return parse<KeyboardLayoutId>(layouts, raw);
}
std::string statsRangeToString(StatsRange range) {
  return std::string(ranges.at(static_cast<std::size_t>(range)));
}
std::optional<StatsRange> tryParseStatsRange(std::string_view raw) {
  return parse<StatsRange>(ranges, raw);
}

std::string categoryToString(BigramCategory cat) {
  constexpr std::array names{"same"sv, "finger"sv, "hand"sv, "alt"sv};
  return std::string(names.at(static_cast<std::size_t>(cat)));
}

std::string errorKindToString(ErrorKind kind) {
  constexpr std::array names{"ahead", "repeat", "samefinger", "adjacent", "samehand", "crosshand", "other"};
  return names.at(static_cast<std::size_t>(kind));
}

std::string relationToString(KeyRelation relation) {
  constexpr std::array names{"unknown", "space", "samekey", "samefinger", "adjacent", "samehand", "crosshand"};
  return names.at(static_cast<std::size_t>(relation));
}

std::optional<KeyPosition> KeyboardLayout::position(char32_t key, KeyboardLayoutId layout) {
  if (key == ' ') return KeyPosition{4, 0, {}, {}};
  const auto& rows = kMaps.at(static_cast<std::size_t>(layout));
  const char code = unshift(key);
  for (std::size_t i = 0; i < rows.size(); ++i) {
    const auto col = rows[i].find(code);
    if (col == std::string_view::npos) continue;
    // Finger numbers map from left pinky (0) to right pinky (7).
    constexpr Rows fingers{"0012334456777", "0123344567777", "01233445677", "0123344567"};
    const auto assignments = i == 3 && layout == KeyboardLayoutId::ColemakDh ?
        "1233344567"sv : fingers[i]; // ANSI Angle Mod
    const auto f = static_cast<Finger>(assignments[col] - '0');
    return KeyPosition{static_cast<int>(i), static_cast<int>(col), f,
                       f <= Finger::LeftIndex ? Hand::Left : Hand::Right};
  }
  return std::nullopt;
}

std::optional<Finger> KeyboardLayout::finger(char32_t key, KeyboardLayoutId layout) {
  const auto p = position(key, layout);
  return p ? p->finger : std::nullopt;
}
std::optional<Hand> KeyboardLayout::hand(char32_t key, KeyboardLayoutId layout) {
  const auto p = position(key, layout);
  return p ? p->hand : std::nullopt;
}

bool KeyboardLayout::areAdjacent(char32_t a, char32_t b, KeyboardLayoutId layout) {
  const auto first = position(a, layout), second = position(b, layout);
  return first && second && adjacent(*first, *second);
}

BigramCategory KeyboardLayout::bigramCategory(char a, char b, KeyboardLayoutId layout) {
  if (a == b) return BigramCategory::SameKey;
  const auto first = position(static_cast<unsigned char>(a), layout);
  const auto second = position(static_cast<unsigned char>(b), layout);
  if (!first || !second || !first->finger || !second->finger) return BigramCategory::Alternate;
  if (first->row == second->row && first->column == second->column) return BigramCategory::SameKey;
  if (first->finger == second->finger) return BigramCategory::SameFinger;
  return first->hand == second->hand ? BigramCategory::SameHand : BigramCategory::Alternate;
}

KeyRelation KeyboardLayout::relation(char32_t a, char32_t b, KeyboardLayoutId layout) {
  if (a == ' ' || b == ' ') return KeyRelation::Space;
  const auto first = position(a, layout), second = position(b, layout);
  if (!first || !second) return KeyRelation::Unknown;
  if (first->row == second->row && first->column == second->column) return KeyRelation::SameKey;
  if (first->finger == second->finger) return KeyRelation::SameFinger;
  if (adjacent(*first, *second)) return KeyRelation::Adjacent;
  return first->hand == second->hand ? KeyRelation::SameHand : KeyRelation::CrossHand;
}

ErrorKind KeyboardLayout::classifyError(std::string_view text, int pos, char32_t typed, KeyboardLayoutId layout) {
  if (pos < 0 || static_cast<std::size_t>(pos) >= text.size()) return ErrorKind::Other;
  const auto i = static_cast<std::size_t>(pos);
  if (i + 1 < text.size() && typed == static_cast<unsigned char>(text[i + 1])) return ErrorKind::Ahead;
  if (i > 0 && typed == static_cast<unsigned char>(text[i - 1])) return ErrorKind::Repeat;
  switch (relation(static_cast<unsigned char>(text[i]), typed, layout)) {
    case KeyRelation::SameFinger: return ErrorKind::SameFinger;
    case KeyRelation::Adjacent: return ErrorKind::Adjacent;
    case KeyRelation::SameHand: return ErrorKind::SameHand;
    case KeyRelation::CrossHand: return ErrorKind::CrossHand;
    default: return ErrorKind::Other;
  }
}

std::string KeyboardLayout::encodeChar(char32_t c) {
  if (c == ' ') return "space";
  if (c == '\b') return "backspace";
  return c ? utf8FromCodepoint(c) : "";
}

std::string KeyboardLayout::wordAt(const std::string& text, int pos) {
  if (pos < 0 || static_cast<std::size_t>(pos) > text.size()) return "";
  auto first = static_cast<std::size_t>(pos);
  auto last = first;
  while (first > 0 && text[first - 1] != ' ') --first;
  while (last < text.size() && text[last] != ' ') ++last;
  return last > first ? text.substr(first, last - first) : "";
}

KeyboardPlatform KeyboardLayout::defaultPlatform() {
#ifdef _WIN32
  return KeyboardPlatform::Windows;
#else
  return KeyboardPlatform::MacOS;
#endif
}

const std::vector<std::vector<KeyCapSpec>>& KeyboardLayout::ansiRows(KeyboardPlatform platform,
                                                                    KeyboardLayoutId layout) {
  static const auto all = [] {
    std::array<std::array<KeyCaps, 4>, 2> caps;
    for (auto p : {KeyboardPlatform::MacOS, KeyboardPlatform::Windows}) {
      for (std::size_t i = 0; i < kMaps.size(); ++i) caps[static_cast<std::size_t>(p)][i] = makeRows(p, i);
    }
    return caps;
  }();
  return all.at(static_cast<std::size_t>(platform)).at(static_cast<std::size_t>(layout));
}

} // namespace weakkey::core

namespace weakkey::core {
int physicalLeaf(char a, char b, KeyboardLayoutId layout) {
  auto x = KeyboardLayout::position(static_cast<unsigned char>(a), layout);
  auto y = KeyboardLayout::position(static_cast<unsigned char>(b), layout);
  if (!x || !y || !x->finger || !y->finger) return -1;
  if (a == b) return 0;
  int d = std::min(2, std::abs(x->row - y->row));
  if (x->hand != y->hand) return 10 + d;
  if (x->finger == y->finger) return 1 + d;
  return 4 + 2*d + ((*x->finger < *y->finger) != (*x->hand == Hand::Left));
}
}

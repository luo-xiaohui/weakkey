#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace weakkey::core {

constexpr double kLatencyCapMs = 2000.0;
constexpr int kTestDurationMs = 60000;
constexpr int kColdSessions = 3;
constexpr double kTargetShare = 0.7;
constexpr int kWordCap = 2;
constexpr std::size_t kDrillWordCount = 20;
constexpr double kHalfLifeSessions = 8.0;
constexpr double kSmoothingK = 10.0;
constexpr double kMinEffectiveN = 8.0;
constexpr double kMinExcessMs = 8.0;
constexpr int kDoneGuardMs = 500;

enum class Mode {
  Letter,
  Bigram,
  Test
};

enum class ThemeMode {
  Auto,
  Light,
  Dark
};

enum class KeyboardDisplayMode {
  Show,
  Hide
};

enum class HeatmapMode {
  Off,
  Latency,
  ErrorRate
};

enum class BigramCategory {
  SameKey,    // "same"   - same key (e.g., ll)
  SameFinger, // "finger" - same finger different key (e.g., ed)
  SameHand,   // "hand"   - same hand different finger (e.g., st)
  Alternate   // "alt"    - alternating hands (e.g., th)
};

enum class ErrorKind {
  Ahead,
  Repeat,
  SameFinger,
  Adjacent,
  SameHand,
  CrossHand,
  Other
};

enum class FocusState {
  Active,
  Done,
  Rest,
  Past
};

std::string modeToString(Mode mode);
Mode modeFromString(const std::string& raw);
std::string modeDisplayName(Mode mode);

std::string categoryToString(BigramCategory cat);
std::string categoryDisplayName(BigramCategory cat);

std::string errorKindToString(ErrorKind kind);
std::string errorKindDisplayName(ErrorKind kind);
std::string errorKindTip(ErrorKind kind);

struct KeystrokeEvent {
  int pos = 0;                 // Target index in text
  char target = '\0';          // Expected character (' ' for space)
  char typed = '\0';           // Typed character ('\b' for backspace)
  bool ok = false;             // Matched target
  bool firstTry = false;       // First non-backspace attempt at pos
  bool isBackspace = false;    // Backspace keystroke
  double dtMs = 0.0;           // Delta from previous keystroke
  std::optional<double> latMs; // Delta from previous correct keystroke (null if first/err/bs)
  double tsMs = 0.0;           // Milliseconds since first keystroke of session
};

struct SessionRecord {
  std::string id;
  Mode mode = Mode::Letter;
  int64_t startedAtMs = 0; // Unix epoch milliseconds
  std::string text;
  std::string parts; // 't' (target) or 'p' (probe), same length as text
  std::vector<std::string> focus;
  bool cold = false;
  bool manual = false;
  bool drill = false;
  std::optional<double> pace;     // WPM if pacing was enabled
  std::optional<double> paceKeep; // Optional compatibility field from older backups
  int pos = 0;                    // Final completed character count
  std::vector<KeystrokeEvent> events;
};

struct SessionSummary {
  double wpm = 0.0;
  double activeWpm = 0.0;
  double acc = 1.0;
  std::optional<double> probeWpm;
  std::optional<double> probeAcc;
  int probeChars = 0;
  double cv = 0.0;
  double rhythmIqr = 0.0;
  int hesitations = 0;
  double medIn = 0.0;
  double meanLat = 0.0;
  int keys = 0;
  int ok = 0;
  int errors = 0;
  int backspaces = 0;
  int chars = 0;
  int durationMs = 0;
  std::optional<double> preErrLat;
  int preErrN = 0;
  int maxStreak = 0;
  std::optional<double> inLat;
  std::optional<double> startLat;
  int startN = 0;
  std::map<ErrorKind, int> kinds;
};

struct RawKeyStat {
  int n = 0;
  int err = 0;
  double latSum = 0.0;
  int latN = 0;
  double sLatSum = 0.0;
  int sLatN = 0;

  double errRate() const { return n > 0 ? static_cast<double>(err) / n : 0.0; }
  std::optional<double> meanLat() const {
    return latN > 0 ? std::optional<double>(latSum / latN) : std::nullopt;
  }
  std::optional<double> wordInitialLat() const {
    return sLatN > 0 ? std::optional<double>(sLatSum / sLatN) : std::nullopt;
  }
};

struct ConfusionMeta {
  int n = 0;
  int ahead = 0;
};

struct AggregateStats {
  std::map<char, RawKeyStat> letters;
  std::map<std::string, RawKeyStat> bigrams;
  std::map<std::string, int> confusions;          // "target>typed" -> count
  std::map<std::string, ConfusionMeta> confMeta;  // "target>typed" -> {n, ahead}
  std::map<ErrorKind, int> errorKinds;
  std::map<ErrorKind, std::vector<std::string>> errorExamples; // up to 6 recent
  double errRate = 0.0;
  double meanLat = 0.0;
  double startLat = 0.0;
  int firstTryLetters = 0;
};

struct CategoryBaseline {
  double expectedLatMs = 190.0;
  double errorRate = 0.0;
  double weightedN = 0.0;
};

struct BigramImpact {
  std::string key;
  double n = 0.0;
  double err = 0.0;
  double latSum = 0.0;
  double latN = 0.0;
  BigramCategory cat = BigramCategory::Alternate;
  double exp = 0.0;
  double catErr = 0.0;
  std::optional<double> lat;
  double latS = 0.0;
  double errS = 0.0;
  double exLatSigned = 0.0;
  double exLat = 0.0;
  double exErr = 0.0;
  double excess = 0.0;
  double freq = 0.05;
  double impact = 0.0; // Extra ms per 1000 words
};

struct LetterImpact {
  char key = '\0';
  double n = 0.0;
  double err = 0.0;
  double fw = 0.0;
  double impact = 0.0;
  double latSum = 0.0;
  double latN = 0.0;
  double expSum = 0.0;
  double exLatSum = 0.0;
  double exErrSum = 0.0;
  double excess = 0.0;
  std::optional<double> lat;
  std::optional<double> exp;
  std::optional<double> exLatSigned;
  double exErr = 0.0;
};

struct ImpactModel {
  std::map<std::string, BigramImpact> bigrams;
  std::map<char, LetterImpact> letters;
  std::map<BigramCategory, CategoryBaseline> categories;
  double errCost = 450.0;
  double meanIn = 190.0;
  double medIn = 190.0;
};

struct FocusItemStatus {
  std::string key;
  FocusState status = FocusState::Past;
  int run = 0;
  int since = 0;
  std::optional<double> startImpact;
  double impact = 0.0;
  std::optional<double> startExcess;
  double excess = 0.0;
  bool excluded = false;
};

struct IdleReason {
  std::vector<std::string> done;
  std::vector<std::string> rest;
};

struct GeneratedSession {
  Mode mode = Mode::Letter;
  std::string text;
  std::string parts;
  std::vector<std::string> focus;
  bool cold = false;
  bool manual = false;
  bool drill = false;
  std::optional<IdleReason> idle;
  std::vector<std::string> drillWords;
  std::map<std::string, std::string> why; // focus item -> explanation tooltip
};

struct AppSettings {
  Mode mode = Mode::Letter;
  int len = 40;
  int targetAcc = 96;
  bool highlightFocus = true;
  KeyboardDisplayMode kbMode = KeyboardDisplayMode::Show;
  HeatmapMode heatMode = HeatmapMode::Off;
  std::vector<std::string> manualLetter;
  std::vector<std::string> manualBigram;
  std::string range = "all";       // "all", "10", "30", "7d"
  std::string statsMode = "all";   // "all", "letter", "bigram", "test"
  std::string statsTab = "overview";
  int minBigramN = 10;
  std::string basis = "probe";     // "probe" or "all"
  bool lookahead = true;
  bool paceOn = true;
  std::optional<int> paceLock;
  ThemeMode theme = ThemeMode::Auto;
  int64_t backupTsMs = 0;
};

inline bool isLowerLetter(char c) {
  return c >= 'a' && c <= 'z';
}

inline int accTenths(double acc) {
  return static_cast<int>(acc * 1000.0 + 0.5);
}

inline bool isAccOk(double acc, int targetPercent) {
  return accTenths(acc) >= targetPercent * 10;
}

} // namespace weakkey::core

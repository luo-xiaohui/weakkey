#pragma once

#include "canonical_v3.hpp"
#include <compare>
#include <concepts>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace weakkey::core {

constexpr double kLatencyCapMs = 2000.0;
constexpr int kTestDurationMs = 60000;
constexpr int kColdSessions = 3;
// How hard automatic rounds push the focus. `target` and `probe` are shares of the round. `power` favours
// words where the focus is dense. A long word with one common letter hardly trains it.
// Letter groups are built key by key: `keys` is the chance that a key is a focus key, `boost` its weight
// among the likely next letters. `group` is the share of natural groups that must contain a focus key.
// `pairPower` replaces `power` for English pairs, where few words hold more than one.
struct FocusPlan { double target=0.7, probe=0.2; int power=0; double keys=0.35; int boost=3; double group=0.7; int pairPower=0; };
constexpr bool isFocusStrength(std::string_view s) {return s=="standard" || s=="strong" || s=="max";}
constexpr FocusPlan focusPlan(std::string_view strength) {
  if(strength=="strong") return {0.8,0.1,3,0.5,6,0.85,3};
  if(strength=="max") return {0.8,0.1,5,0.65,12,1,7};
  return {};
}
// Repeated multiplication keeps C++ and JavaScript bit-identical.
constexpr double focusGain(std::size_t hits,std::size_t length,int power) {
  double gain=1;
  if(hits>0 && length>0) for(int i=0;i<power;++i) gain*=static_cast<double>(hits)/static_cast<double>(length);
  return gain;
}
// Progress is measured on random common words. Six of them give the 20 characters that takes.
constexpr std::size_t kMinRandomWords = 6;
constexpr int kWordCap = 2;
constexpr std::size_t kDrillWordCount = 20;
constexpr double kHalfLifeSessions = 8.0;
constexpr double kSmoothingK = 10.0; // Legacy v2 summary metadata only.
constexpr double kLatSmoothingK = 8.0;
constexpr double kErrSmoothingK = 20.0;
// Bonferroni-scaled latency & error confidence multipliers (26 letters vs 676 bigrams).
constexpr double kLetterLatZ = 2.7;
constexpr double kBigramLatZ = 3.6;
constexpr double kErrZ = 2.0;
constexpr double kMinExcessLowMs = 2.0;
constexpr double kMinEffectiveN = 4.0;
constexpr double kMinExcessMs = 8.0;
constexpr double thresholdMs(double medIn) {
  return 0.04 * medIn > kMinExcessMs ? 0.04 * medIn : kMinExcessMs;
}
constexpr int kDoneGuardMs = 500;

enum class Mode {
  Letter,
  Bigram,
  Test,
  Custom,
  Affix
};

enum class KeyboardLayoutId { QwertyUs, Colemak, ColemakDh, Dvorak };
enum class Finger {
  LeftPinky, LeftRing, LeftMiddle, LeftIndex, RightIndex, RightMiddle, RightRing, RightPinky
};
enum class Hand { Left, Right };
enum class KeyRelation { Unknown, Space, SameKey, SameFinger, Adjacent, SameHand, CrossHand };
enum class StatsRange { All, Today, Last7Days, Last30Days, Last10Sessions, Last30Sessions };

constexpr std::size_t kMaxCustomChars = 10000;

constexpr bool isUnicodeScalar(char32_t c) {
  return c <= 0x10ffff && !(c >= 0xd800 && c <= 0xdfff);
}

inline std::string utf8FromCodepoint(char32_t c) {
  if (!isUnicodeScalar(c)) throw std::invalid_argument("Invalid Unicode scalar");
  if (c < 128) return std::string(1, static_cast<char>(c));
  const unsigned n = c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
  std::string result(n, 0);
  for (unsigned i = n - 1; i > 0; --i) {
    result[i] = static_cast<char>(0x80 | (c & 63));
    c >>= 6;
  }
  result[0] = static_cast<char>((n == 2 ? 0xc0U : n == 3 ? 0xe0U : 0xf0U) | c);
  return result;
}

inline std::optional<char32_t> tryDecodeSingleUtf8(std::string_view s) {
  if (s.empty() || s.size() > 4) return std::nullopt;
  const auto lead = static_cast<unsigned char>(s.front());
  if (s.size() == 1 && lead <= 127) return lead;
  if (lead < 0xc2 || lead > 0xf4) return std::nullopt;
  const unsigned n = lead < 0xe0 ? 2 : lead < 0xf0 ? 3 : 4;
  if (s.size() != n) return std::nullopt;
  char32_t c = lead & (0x7fU >> n);
  for (unsigned i = 1; i < n; ++i) {
    const auto b = static_cast<unsigned char>(s[i]);
    if ((b & 0xc0) != 0x80) return std::nullopt;
    c = (c << 6) | (b & 63U);
  }
  if (!isUnicodeScalar(c) || (n == 3 && c < 0x800) || (n == 4 && c < 0x10000)) return std::nullopt;
  return c;
}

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
  Past,
  Verify,  // The next two exist only where mastery is checked, not in the built-in English deck.
  Review
};

std::string modeToString(Mode mode);
std::optional<Mode> tryParseMode(std::string_view raw);
std::string layoutToString(KeyboardLayoutId layout);
std::optional<KeyboardLayoutId> tryParseLayout(std::string_view raw);
std::string statsRangeToString(StatsRange range);
std::optional<StatsRange> tryParseStatsRange(std::string_view raw);
std::string categoryToString(BigramCategory cat);
std::string errorKindToString(ErrorKind kind);
std::string relationToString(KeyRelation relation);

struct ConfusionKey {
  char target;
  char32_t typed;
  auto operator<=>(const ConfusionKey&) const = default;
};

struct ErrorExample {
  std::string word;
  char target;
  char32_t typed;
  KeyboardLayoutId layout;
  bool operator==(const ErrorExample&) const = default;
};

struct FocusExplanation {
  bool manual = false;
  std::optional<double> latencyDeltaMs;
  double errorCostMs = 0;
  std::optional<double> secondsPerThousandWords;
  int consecutiveSessions = 0;
  bool bottleneck = false;
  bool operator==(const FocusExplanation&) const = default;
};

enum class ShiftSide { L, R, Unknown };

// Nested records have an open schema. Store their complete JSON, including
// producer-specific annotations, without a dependency on the storage parser.
struct TextUnit {
  std::string json;
  bool operator==(const TextUnit&) const = default;
};
struct ProbePlanEntry {
  std::string json;
  bool operator==(const ProbePlanEntry&) const = default;
};
struct WordBankEntry {
  std::string json;
  bool operator==(const WordBankEntry&) const = default;
};
struct ClockWatermark {
  std::string scopeKey, json;
  bool operator==(const ClockWatermark&) const = default;
};
struct WordBankRecord {
  std::string id, hash, name, lang, kind = "list";
  int revision = 1;
  std::int64_t createdAt = 0;
  int normalizerVersion = 1, tokenizerVersion = 1, tokenCount = 0;
  std::string freqMode = "general";
  bool sandbox = false;
  std::vector<WordBankEntry> entries;
  bool operator==(const WordBankRecord&) const = default;
};

// C++ list initialization forbids implicit narrowing in both directions.
// v2 controller aggregates supply char and HistoryCache::Observation consumes
// char. Keep the conversion local to this field and never truncate Unicode.
struct TargetScalar {
  char32_t value;
  constexpr TargetScalar(char32_t c = 0) : value(c) {}
  template<class T> requires std::same_as<T, char>
  constexpr TargetScalar(T c) : value(static_cast<unsigned char>(c)) {}
  constexpr operator char32_t() const { return value; }
  template<class T> requires std::same_as<T, char>
  constexpr operator T() const { return value < 128 ? static_cast<char>(value) : '\0'; }
};

struct KeystrokeEvent {
  int pos = 0;                 // Target index in text
  TargetScalar target = U'\0'; // Expected character (' ' for space)
  char32_t typed = '\0';       // Typed character ('\b' for backspace)
  bool ok = false;             // Matched target
  bool firstTry = false;       // First non-backspace attempt at pos
  bool isBackspace = false;    // Backspace keystroke
  double dtMs = 0.0;           // Delta from previous keystroke, zero on the first
  std::optional<double> latMs; // Delta from previous correct keystroke (null if first/err/bs)
  double tsMs = 0.0;           // Milliseconds since first keystroke of session
  std::optional<ShiftSide> shift{};
  std::optional<double> upMs{};
  bool nullDt = false;
  bool operator==(const KeystrokeEvent&) const = default;
};

struct SessionRecord {
  std::string id;
  Mode mode = Mode::Letter;
  int64_t startedAtMs = 0; // Unix epoch milliseconds
  std::string text;
  std::string parts; // 't' (target), 'p' (assessment), 'e' (exploration), or 'c' (custom), same length as text
  std::vector<std::string> focus;
  bool cold = false;
  bool manual = false;
  bool drill = false;
  std::optional<double> pace;     // WPM if pacing was enabled
  std::optional<double> paceKeep; // Optional compatibility field from older backups
  int pos = 0;                    // Final completed character count
  std::vector<KeystrokeEvent> events;
  KeyboardLayoutId layout = KeyboardLayoutId::QwertyUs;
  std::string track = "en", schemeId = "none";
  int schemeVersion = 1;
  std::optional<std::string> bankId{}, bankHash{};
  std::string source = "legacy", displayText{};
  std::vector<TextUnit> units{};
  int utcOffsetMin = 0;
  std::int64_t seed = 0;
  int policyVersion = 0, probeVersion = 0;
  std::vector<ProbePlanEntry> probePlan{};
  std::string legacyJson{};
  bool operator==(const SessionRecord&) const = default;
};

struct SessionSummary {
  double wpm = 0.0;
  double activeWpm = 0.0;
  double acc = 1.0;
  std::optional<double> probeWpm;
  std::optional<double> probeAcc;
  int probeChars = 0;
  bool hasProbe = false;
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
  int completedUnits=0;
  double speed=0, probeSpeed=0, keysPerUnit=0;
  v3::SpeedUnit speedUnit=v3::SpeedUnit::Wpm;
  std::map<std::string,int> codeErrors{};
  bool operator==(const SessionSummary&) const = default;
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
  bool operator==(const RawKeyStat&) const = default;
};

struct ConfusionMeta {
  int n = 0;
  int ahead = 0;
  std::map<KeyRelation, int> relations;
  bool operator==(const ConfusionMeta&) const = default;
};

struct AggregateStats {
  std::map<char, RawKeyStat> letters;
  std::map<std::string, RawKeyStat> bigrams;
  std::map<ConfusionKey, int> confusions;
  std::map<ConfusionKey, ConfusionMeta> confMeta;
  std::map<ErrorKind, int> errorKinds;
  std::map<ErrorKind, std::vector<ErrorExample>> errorExamples; // up to 6 recent
  double errRate = 0.0;
  double meanLat = 0.0;
  double startLat = 0.0;
  int firstTryLetters = 0;
  bool operator==(const AggregateStats&) const = default;
};

struct CategoryBaseline {
  double expectedLatMs = 190.0;
  double errorRate = 0.0;
  double weightedN = 0.0;
  bool operator==(const CategoryBaseline&) const = default;
};

struct BigramImpact {
  std::string key;
  double n = 0.0;
  double err = 0.0;
  double latSum = 0.0;
  double latN = 0.0;
  BigramCategory cat = BigramCategory::Alternate; // dominant category by weighted samples
  std::map<BigramCategory, double> categoryWeights;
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
  double latSqSum = 0.0;
  double w2 = 0.0;
  double latW2 = 0.0;
  double nEff = 0.0;
  double latNEff = 0.0;
  double seLat = 0.0;
  double seErr = 0.0;
  double excessLow = 0.0;
  double impactLow = 0.0;
  bool needsRetest = false;
  bool operator==(const BigramImpact&) const = default;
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
  double resSum = 0.0;
  double resSqSum = 0.0;
  double catErr = 0.0;
  double errS = 0.0;
  double exLat = 0.0;
  double w2 = 0.0;
  double latW2 = 0.0;
  double nEff = 0.0;
  double latNEff = 0.0;
  double seLat = 0.0;
  double seErr = 0.0;
  double excessLow = 0.0;
  double impactLow = 0.0;
  bool needsRetest = false;
  bool operator==(const LetterImpact&) const = default;
};

struct ImpactModel {
  std::map<std::string, BigramImpact> bigrams;
  std::map<char, LetterImpact> letters;
  std::map<BigramCategory, CategoryBaseline> categories;
  double errCost = 450.0;
  double meanIn = 190.0;
  double medIn = 190.0;
  bool operator==(const ImpactModel&) const = default;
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
  bool operator==(const FocusItemStatus&) const = default;
};

struct IdleReason {
  std::vector<std::string> done;
  std::vector<std::string> rest;
};

struct ScopeKey {
  KeyboardLayoutId layout = KeyboardLayoutId::QwertyUs;
  std::string track = "en", schemeId = "none", partitionId{};
  auto operator<=>(const ScopeKey&) const = default;
};
inline std::string clockKey(const ScopeKey& s) {
  return layoutToString(s.layout)+"|"+s.track+"|"+s.schemeId+"|"+s.partitionId;
}
// Length framing keeps imported IDs and hashes unambiguous in UI selectors.
inline std::string bankKey(const std::string& id,const std::string& hash) {
  return std::to_string(id.size())+":"+id+hash;
}
inline std::string bankKey(const WordBankRecord& b) { return bankKey(b.id,b.hash); }
inline std::string bankKey(const SessionRecord& s) { return bankKey(s.bankId.value_or(""),s.bankHash.value_or("")); }
struct PreparedUnit {
  int start = 0, length = 0, word = 0;
  std::string syllable;
};
struct PreparedText {
  std::string displayText, targetKeys;
  std::vector<PreparedUnit> units;
  std::vector<int> keyToUnit, unitToWord;
  std::vector<int> skippedIndent{};
  int skippedWords=0;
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
  std::map<std::string, FocusExplanation> why;
  KeyboardLayoutId layout = KeyboardLayoutId::QwertyUs;
  std::optional<PreparedText> prepared{};
  std::vector<bool> highlightMask{};
  bool limitedCoverage=false;
  int skippedWords=0;
  std::string warning{};
  ScopeKey scope{};
  std::vector<ProbePlanEntry> probePlan{};
  std::uint32_t seed = 0;
  std::optional<std::string> bankId{}, bankHash{};
};

// Letter groups train single keys, and affixes are an English exercise.
constexpr bool modeAllowed(std::string_view track,Mode m) {
  if(track=="keys") return m==Mode::Letter || m==Mode::Test;
  return m!=Mode::Affix || track=="en";
}
// In menu order.
inline constexpr std::array kModeOrder{Mode::Letter,Mode::Bigram,Mode::Affix,Mode::Test,Mode::Custom};

struct TrackPrefs {
  Mode mode=Mode::Letter;
  int wordCount=40,targetAcc=96;
  bool showKeyboard=true;
  HeatmapMode heatMode=HeatmapMode::Off;
  bool pacer=true;
  std::string rubyLayout="pinyin_top",zhHintMode="always",spHintMode="always",spKeycapHintMode="always";
  bool codeShiftGuide=true,codeSameHandWarn=true,codeAutoSkipIndent=false;
  bool operator==(const TrackPrefs&) const = default;
};
bool validFocus(std::string_view track,Mode mode,std::string_view key);
struct AppSettings {
  std::map<std::string,TrackPrefs> trackPrefs{};
  std::map<std::string,std::vector<std::string>> manualFocusByScope{};
  Mode mode = Mode::Letter;
  int len = 40;
  int targetAcc = 96;
  bool highlightFocus = true;
  KeyboardDisplayMode kbMode = KeyboardDisplayMode::Show;
  bool keyboardDimmed = false;     // Owned by the window. Kept here only for backups.
  HeatmapMode heatMode = HeatmapMode::Off;
  std::vector<std::string> manualLetter;
  std::vector<std::string> manualBigram;
  StatsRange statsRange = StatsRange::All;
  KeyboardLayoutId layout = KeyboardLayoutId::QwertyUs;
  std::string statsMode = "all";   // "all", "letter", "bigram", "test"
  std::string statsTab = "overview";
  int minBigramN = 10;
  std::string basis = "probe";     // "probe" or "all"
  bool lookahead = true;
  bool wrongCharHint = true;
  bool paceOn = true;
  bool paceCaret = false;
  std::optional<int> paceLock;
  ThemeMode theme = ThemeMode::Auto;
  int64_t backupTsMs = 0;
  std::string track = "en", schemeId = "none", activeBankId, freqMode = "general";
  std::string rubyLayout = "pinyin_top", hintMode = "always";
  std::string activeBankHash;
  bool codeLenMigrated = true;
  std::string focusStrength = "strong"; // See focusPlan().
  bool selects(const WordBankRecord& b) const {
    return b.id==activeBankId && (activeBankHash.empty() || b.hash==activeBankHash);
  }
  void clearBank(){activeBankId.clear();activeBankHash.clear();}
  static std::string familyOf(const std::string& t) {return v3::capabilities(t).isChinese?"zh":t.empty()?"en":t;}
  std::string family() const {return familyOf(track);}
  // Pasted texts are kept apart: a passage is no use as code.
  std::string customKey() const {return track+"|"+schemeId;}
  // The accuracy goal of a track, which need not be the one being practised.
  int targetFor(const std::string& t) const {
    if(familyOf(t)==family()) return targetAcc;
    const auto it=trackPrefs.find(familyOf(t));
    return it==trackPrefs.end()?TrackPrefs{}.targetAcc:it->second.targetAcc;
  }
  std::string focusScope(Mode m,const std::string& partition={}) const {
    return track+"|"+schemeId+"|"+layoutToString(layout)+"|"+partition+"|"+modeToString(m);
  }
  std::vector<std::string>& manualFor(const ScopeKey& scope,Mode m) {
    auto& list=(m==Mode::Letter || m==Mode::Bigram) && scope.track=="en" && scope.partitionId.empty() && scope.layout==KeyboardLayoutId::QwertyUs
        ? (m==Mode::Letter?manualLetter:manualBigram)
        : manualFocusByScope[scope.track+"|"+scope.schemeId+"|"+layoutToString(scope.layout)+"|"+scope.partitionId+"|"+modeToString(m)];
    std::erase_if(list,[&](const auto& k){return !validFocus(scope.track,m,k);});
    return list;
  }
  std::vector<std::string>& manualFor(Mode m,const std::string& partition={}) {
    return manualFor({layout,track,schemeId,partition},m);
  }
  static constexpr int kKeysLength = 30;
  static constexpr int kCodeLength = 120; // Several lines, so that one can stay a random probe.
  TrackPrefs& prefs(const std::string& id) {
    const auto [it,fresh]=trackPrefs.try_emplace(id);
    if(fresh && id=="code") it->second.wordCount=kCodeLength;
    if(fresh && id=="keys") it->second.wordCount=kKeysLength;
    return it->second;
  }
  // v3.0.0 used 40 characters for code. Replace that old default once.
  void migrateCodeLength() {
    if(codeLenMigrated) return;
    codeLenMigrated=true;
    if(auto it=trackPrefs.find("code");it!=trackPrefs.end() && it->second.wordCount==40) it->second.wordCount=kCodeLength;
    if(track=="code" && len==40) len=kCodeLength;
  }
  void rememberTrack() {
    auto& p=prefs(family());
    p.mode=mode; p.wordCount=len; p.targetAcc=targetAcc;
    p.showKeyboard=kbMode==KeyboardDisplayMode::Show;
    p.heatMode=heatMode; p.pacer=paceOn; p.rubyLayout=rubyLayout;
    (track=="zh-shuangpin"?p.spHintMode:p.zhHintMode)=hintMode;
  }
  bool allowsMode(Mode m) const {return modeAllowed(track,m);}
  void restoreTrack() {
    const auto& p=prefs(family());
    mode=allowsMode(p.mode)?p.mode:Mode::Letter; len=p.wordCount; targetAcc=p.targetAcc;
    kbMode=p.showKeyboard?KeyboardDisplayMode::Show:KeyboardDisplayMode::Hide;
    heatMode=p.heatMode; paceOn=p.pacer; rubyLayout=p.rubyLayout;
    hintMode=track=="zh-shuangpin"?p.spHintMode:p.zhHintMode;
  }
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

namespace weakkey::core {
struct FocusFlags { bool resting=false, stale=false, limitedCoverage=false; };
enum class Phase { Active, PendingVerify, Done, ReviewDue, Relapsed };
// One appearance of a unit: sums over its keys, so a long syllable counts once.
struct FocusLook {
  int n=0, wrong=0, round=0, available=3;
  double log=0, ease=0, mu=0, clean=1, fair=1;
  bool start=false;
};
struct FocusCapsuleVM {
  Phase phase = Phase::Active;
  FocusFlags flags{};
  int pendingDay=0, pendingRound=0, dueDay=0, stage=0;
  int maxObservedDay=0;
  std::int64_t maxObservedTsMs=0;
  std::map<std::string,int> words{};
  std::vector<FocusLook> checks{};
};
// `Ready` once training evidence suffices, then `Pass` or `Fail` for the held-out words.
enum class Verdict { None, Ready, Pass, Fail };
struct FocusEvidence {
  int currentDay=0, regularSeq=0;
  std::int64_t tsMs=0;
  Verdict verdict=Verdict::None;
};
struct FocusProgress { double from=0, to=0; };
struct CausalReasonVM {
  double baseline=0, predicted=0, latencyDeltaMs=0, errorCostMs=0, excessLowMs=0;
  double effectiveN=0, attempts=0, errors=0;
  std::string tier="explore";
  double savedSecPerK=0;
  bool hasSamples=false;
  std::int64_t rawAttempts=0;
};
struct ShuangpinMasteryVM {
  std::map<std::string,int> levels;
};
struct PhoneticConfusionSummaryVM {
  std::map<std::string,int> counts;
};
struct ScopeHealthVM {
  int keystrokes=0, regularSeq=0, maxObservedDay=0;
  std::int64_t maxObservedTsMs=0;
  double medIn=190, errCost=450;
};
struct ImpactV3 {
  ScopeKey scope{};
  std::map<std::string,int> codeErrors{};
  ScopeHealthVM health;
  ShuangpinMasteryVM mastery;
  PhoneticConfusionSummaryVM phonetic;
  std::map<std::string,CausalReasonVM> units;
};
}

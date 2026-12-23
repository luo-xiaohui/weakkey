#pragma once
// AUTO-GENERATED from spec/canonical-v3.json via scripts/generate-canonical.mjs — DO NOT EDIT DIRECTLY

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace weakkey::v3 {

inline constexpr std::string_view kCanonicalVersion = "3.0.0";
inline constexpr std::string_view kCanonicalSpecHash = "31352b1748d9aa1a";

enum class Track : std::uint8_t {
  En = 0,
  ZhQuanpin = 1,
  ZhShuangpin = 2,
  Code = 3,
  Keys = 4
};

inline constexpr std::array<Track, 5> kAllTracks = {
  Track::En, Track::ZhQuanpin, Track::ZhShuangpin, Track::Code, Track::Keys
};

constexpr std::string_view toString(Track value) noexcept {
  switch (value) {
    case Track::En: return "en";
    case Track::ZhQuanpin: return "zh-quanpin";
    case Track::ZhShuangpin: return "zh-shuangpin";
    case Track::Code: return "code";
    case Track::Keys: return "keys";
  }
  return "";
}

constexpr std::optional<Track> parseTrack(std::string_view raw) noexcept {
  if (raw == "en") return Track::En;
  if (raw == "zh-quanpin") return Track::ZhQuanpin;
  if (raw == "zh-shuangpin") return Track::ZhShuangpin;
  if (raw == "code") return Track::Code;
  if (raw == "keys") return Track::Keys;
  return std::nullopt;
}

enum class SchemeId : std::uint8_t {
  None = 0,
  Quanpin = 1,
  Xiaohe = 2,
  Ziranma = 3,
  Microsoft = 4,
  Sogou = 5,
  Abc = 6,
  CodeSymbols = 7,
  CodeCpp = 8,
  CodePython = 9,
  CodeJsts = 10,
  CodeJava = 11,
  KeysRandom = 12,
  KeysSmooth = 13
};

inline constexpr std::array<SchemeId, 14> kAllSchemeIds = {
  SchemeId::None, SchemeId::Quanpin, SchemeId::Xiaohe, SchemeId::Ziranma, SchemeId::Microsoft, SchemeId::Sogou, SchemeId::Abc, SchemeId::CodeSymbols, SchemeId::CodeCpp, SchemeId::CodePython, SchemeId::CodeJsts, SchemeId::CodeJava, SchemeId::KeysRandom, SchemeId::KeysSmooth
};

constexpr std::string_view toString(SchemeId value) noexcept {
  switch (value) {
    case SchemeId::None: return "none";
    case SchemeId::Quanpin: return "quanpin";
    case SchemeId::Xiaohe: return "xiaohe";
    case SchemeId::Ziranma: return "ziranma";
    case SchemeId::Microsoft: return "microsoft";
    case SchemeId::Sogou: return "sogou";
    case SchemeId::Abc: return "abc";
    case SchemeId::CodeSymbols: return "code_symbols";
    case SchemeId::CodeCpp: return "code_cpp";
    case SchemeId::CodePython: return "code_python";
    case SchemeId::CodeJsts: return "code_jsts";
    case SchemeId::CodeJava: return "code_java";
    case SchemeId::KeysRandom: return "keys_random";
    case SchemeId::KeysSmooth: return "keys_smooth";
  }
  return "";
}

constexpr std::optional<SchemeId> parseSchemeId(std::string_view raw) noexcept {
  if (raw == "none") return SchemeId::None;
  if (raw == "quanpin") return SchemeId::Quanpin;
  if (raw == "xiaohe") return SchemeId::Xiaohe;
  if (raw == "ziranma") return SchemeId::Ziranma;
  if (raw == "microsoft") return SchemeId::Microsoft;
  if (raw == "sogou") return SchemeId::Sogou;
  if (raw == "abc") return SchemeId::Abc;
  if (raw == "code_symbols") return SchemeId::CodeSymbols;
  if (raw == "code_cpp") return SchemeId::CodeCpp;
  if (raw == "code_python") return SchemeId::CodePython;
  if (raw == "code_jsts") return SchemeId::CodeJsts;
  if (raw == "code_java") return SchemeId::CodeJava;
  if (raw == "keys_random") return SchemeId::KeysRandom;
  if (raw == "keys_smooth") return SchemeId::KeysSmooth;
  return std::nullopt;
}

enum class Source : std::uint8_t {
  Builtin = 0,
  Installed = 1,
  Sandbox = 2,
  Temporary = 3,
  Legacy = 4
};

inline constexpr std::array<Source, 5> kAllSources = {
  Source::Builtin, Source::Installed, Source::Sandbox, Source::Temporary, Source::Legacy
};

constexpr std::string_view toString(Source value) noexcept {
  switch (value) {
    case Source::Builtin: return "builtin";
    case Source::Installed: return "installed";
    case Source::Sandbox: return "sandbox";
    case Source::Temporary: return "temporary";
    case Source::Legacy: return "legacy";
  }
  return "";
}

constexpr std::optional<Source> parseSource(std::string_view raw) noexcept {
  if (raw == "builtin") return Source::Builtin;
  if (raw == "installed") return Source::Installed;
  if (raw == "sandbox") return Source::Sandbox;
  if (raw == "temporary") return Source::Temporary;
  if (raw == "legacy") return Source::Legacy;
  return std::nullopt;
}

enum class FocusState : std::uint8_t {
  Active = 0,
  PendingVerify = 1,
  Done = 2,
  ReviewDue = 3,
  Relapsed = 4
};

inline constexpr std::array<FocusState, 5> kAllFocusStates = {
  FocusState::Active, FocusState::PendingVerify, FocusState::Done, FocusState::ReviewDue, FocusState::Relapsed
};

constexpr std::string_view toString(FocusState value) noexcept {
  switch (value) {
    case FocusState::Active: return "active";
    case FocusState::PendingVerify: return "pending_verify";
    case FocusState::Done: return "done";
    case FocusState::ReviewDue: return "review_due";
    case FocusState::Relapsed: return "relapsed";
  }
  return "";
}

constexpr std::optional<FocusState> parseFocusState(std::string_view raw) noexcept {
  if (raw == "active") return FocusState::Active;
  if (raw == "pending_verify") return FocusState::PendingVerify;
  if (raw == "done") return FocusState::Done;
  if (raw == "review_due") return FocusState::ReviewDue;
  if (raw == "relapsed") return FocusState::Relapsed;
  return std::nullopt;
}

enum class FreqMode : std::uint8_t {
  General = 0,
  Auto = 1,
  BankOnly = 2
};

inline constexpr std::array<FreqMode, 3> kAllFreqModes = {
  FreqMode::General, FreqMode::Auto, FreqMode::BankOnly
};

constexpr std::string_view toString(FreqMode value) noexcept {
  switch (value) {
    case FreqMode::General: return "general";
    case FreqMode::Auto: return "auto";
    case FreqMode::BankOnly: return "bank_only";
  }
  return "";
}

constexpr std::optional<FreqMode> parseFreqMode(std::string_view raw) noexcept {
  if (raw == "general") return FreqMode::General;
  if (raw == "auto") return FreqMode::Auto;
  if (raw == "bank_only") return FreqMode::BankOnly;
  return std::nullopt;
}

enum class LexiconKind : std::uint8_t {
  List = 0,
  Corpus = 1
};

inline constexpr std::array<LexiconKind, 2> kAllLexiconKinds = {
  LexiconKind::List, LexiconKind::Corpus
};

constexpr std::string_view toString(LexiconKind value) noexcept {
  switch (value) {
    case LexiconKind::List: return "list";
    case LexiconKind::Corpus: return "corpus";
  }
  return "";
}

constexpr std::optional<LexiconKind> parseLexiconKind(std::string_view raw) noexcept {
  if (raw == "list") return LexiconKind::List;
  if (raw == "corpus") return LexiconKind::Corpus;
  return std::nullopt;
}

enum class RubyLayout : std::uint8_t {
  PinyinTop = 0,
  HanziTop = 1
};

inline constexpr std::array<RubyLayout, 2> kAllRubyLayouts = {
  RubyLayout::PinyinTop, RubyLayout::HanziTop
};

constexpr std::string_view toString(RubyLayout value) noexcept {
  switch (value) {
    case RubyLayout::PinyinTop: return "pinyin_top";
    case RubyLayout::HanziTop: return "hanzi_top";
  }
  return "";
}

constexpr std::optional<RubyLayout> parseRubyLayout(std::string_view raw) noexcept {
  if (raw == "pinyin_top") return RubyLayout::PinyinTop;
  if (raw == "hanzi_top") return RubyLayout::HanziTop;
  return std::nullopt;
}

enum class HintMode : std::uint8_t {
  Always = 0,
  SmartFade = 1,
  ErrorOnly = 2
};

inline constexpr std::array<HintMode, 3> kAllHintModes = {
  HintMode::Always, HintMode::SmartFade, HintMode::ErrorOnly
};

constexpr std::string_view toString(HintMode value) noexcept {
  switch (value) {
    case HintMode::Always: return "always";
    case HintMode::SmartFade: return "smart_fade";
    case HintMode::ErrorOnly: return "error_only";
  }
  return "";
}

constexpr std::optional<HintMode> parseHintMode(std::string_view raw) noexcept {
  if (raw == "always") return HintMode::Always;
  if (raw == "smart_fade") return HintMode::SmartFade;
  if (raw == "error_only") return HintMode::ErrorOnly;
  return std::nullopt;
}

enum class StatsTab : std::uint8_t {
  Overview = 0,
  Trend = 1,
  Weakness = 2,
  Errors = 3,
  Records = 4
};

inline constexpr std::array<StatsTab, 5> kAllStatsTabs = {
  StatsTab::Overview, StatsTab::Trend, StatsTab::Weakness, StatsTab::Errors, StatsTab::Records
};

constexpr std::string_view toString(StatsTab value) noexcept {
  switch (value) {
    case StatsTab::Overview: return "overview";
    case StatsTab::Trend: return "trend";
    case StatsTab::Weakness: return "weakness";
    case StatsTab::Errors: return "errors";
    case StatsTab::Records: return "records";
  }
  return "";
}

constexpr std::optional<StatsTab> parseStatsTab(std::string_view raw) noexcept {
  if (raw == "overview") return StatsTab::Overview;
  if (raw == "trend") return StatsTab::Trend;
  if (raw == "weakness") return StatsTab::Weakness;
  if (raw == "errors") return StatsTab::Errors;
  if (raw == "records") return StatsTab::Records;
  return std::nullopt;
}

enum class WeaknessSubTab : std::uint8_t {
  Letters = 0,
  Bigrams = 1,
  Keys = 2,
  InitialsFinals = 3,
  Syllables = 4,
  KeySlots = 5,
  SpPairs = 6,
  CrossChar = 7,
  Symbols = 8,
  Operators = 9,
  Shift = 10
};

inline constexpr std::array<WeaknessSubTab, 11> kAllWeaknessSubTabs = {
  WeaknessSubTab::Letters, WeaknessSubTab::Bigrams, WeaknessSubTab::Keys, WeaknessSubTab::InitialsFinals, WeaknessSubTab::Syllables, WeaknessSubTab::KeySlots, WeaknessSubTab::SpPairs, WeaknessSubTab::CrossChar, WeaknessSubTab::Symbols, WeaknessSubTab::Operators, WeaknessSubTab::Shift
};

constexpr std::string_view toString(WeaknessSubTab value) noexcept {
  switch (value) {
    case WeaknessSubTab::Letters: return "letters";
    case WeaknessSubTab::Bigrams: return "bigrams";
    case WeaknessSubTab::Keys: return "keys";
    case WeaknessSubTab::InitialsFinals: return "initials_finals";
    case WeaknessSubTab::Syllables: return "syllables";
    case WeaknessSubTab::KeySlots: return "key_slots";
    case WeaknessSubTab::SpPairs: return "sp_pairs";
    case WeaknessSubTab::CrossChar: return "cross_char";
    case WeaknessSubTab::Symbols: return "symbols";
    case WeaknessSubTab::Operators: return "operators";
    case WeaknessSubTab::Shift: return "shift";
  }
  return "";
}

constexpr std::optional<WeaknessSubTab> parseWeaknessSubTab(std::string_view raw) noexcept {
  if (raw == "letters") return WeaknessSubTab::Letters;
  if (raw == "bigrams") return WeaknessSubTab::Bigrams;
  if (raw == "keys") return WeaknessSubTab::Keys;
  if (raw == "initials_finals") return WeaknessSubTab::InitialsFinals;
  if (raw == "syllables") return WeaknessSubTab::Syllables;
  if (raw == "key_slots") return WeaknessSubTab::KeySlots;
  if (raw == "sp_pairs") return WeaknessSubTab::SpPairs;
  if (raw == "cross_char") return WeaknessSubTab::CrossChar;
  if (raw == "symbols") return WeaknessSubTab::Symbols;
  if (raw == "operators") return WeaknessSubTab::Operators;
  if (raw == "shift") return WeaknessSubTab::Shift;
  return std::nullopt;
}

enum class SpeedUnit { Wpm, CpmHanzi, CpmChars };
enum class LengthUnit { Words, Hanzi, Chars };
enum class KeyDomainId { En26, Sp27, CodeAscii95 };
struct TrackCapabilities {
  bool usesRuby, usesShift, isChinese, isCode, supportsWordBank;
  SpeedUnit speedUnit;
  LengthUnit lengthUnit;
  KeyDomainId keyDomain;
};
constexpr TrackCapabilities capabilities(Track track) noexcept {
  switch (track) {
    case Track::En: return {false, false, false, false, true, SpeedUnit::Wpm, LengthUnit::Words, KeyDomainId::En26};
    case Track::ZhQuanpin: return {true, false, true, false, true, SpeedUnit::CpmHanzi, LengthUnit::Hanzi, KeyDomainId::En26};
    case Track::ZhShuangpin: return {true, false, true, false, true, SpeedUnit::CpmHanzi, LengthUnit::Hanzi, KeyDomainId::Sp27};
    case Track::Code: return {false, true, false, true, false, SpeedUnit::CpmChars, LengthUnit::Chars, KeyDomainId::CodeAscii95};
    case Track::Keys: return {false, false, false, false, false, SpeedUnit::Wpm, LengthUnit::Words, KeyDomainId::En26};
  }
  return {};
}
constexpr TrackCapabilities capabilities(std::string_view raw) noexcept {
  auto t = parseTrack(raw);
  return t ? capabilities(*t) : TrackCapabilities{};
}
constexpr bool isShuangpinScheme(SchemeId scheme) noexcept {
  return scheme == SchemeId::Xiaohe || scheme == SchemeId::Ziranma || scheme == SchemeId::Microsoft || scheme == SchemeId::Sogou || scheme == SchemeId::Abc;
}

constexpr bool isValidTrackScheme(Track track, SchemeId scheme) noexcept {
  switch (track) {
    case Track::En: return scheme == SchemeId::None;
    case Track::ZhQuanpin: return scheme == SchemeId::Quanpin;
    case Track::ZhShuangpin: return scheme == SchemeId::Xiaohe || scheme == SchemeId::Ziranma || scheme == SchemeId::Microsoft || scheme == SchemeId::Sogou || scheme == SchemeId::Abc;
    case Track::Code: return scheme == SchemeId::CodeSymbols || scheme == SchemeId::CodeCpp || scheme == SchemeId::CodePython || scheme == SchemeId::CodeJsts || scheme == SchemeId::CodeJava;
    case Track::Keys: return scheme == SchemeId::KeysRandom || scheme == SchemeId::KeysSmooth;
  }
  return false;
}

constexpr bool isValidTrackScheme(std::string_view trackRaw, std::string_view schemeRaw) noexcept {
  const auto track = parseTrack(trackRaw);
  const auto scheme = parseSchemeId(schemeRaw);
  return track.has_value() && scheme.has_value() && isValidTrackScheme(*track, *scheme);
}

constexpr SchemeId defaultSchemeForTrack(Track track) noexcept {
  switch (track) {
    case Track::En: return SchemeId::None;
    case Track::ZhQuanpin: return SchemeId::Quanpin;
    case Track::ZhShuangpin: return SchemeId::Xiaohe;
    case Track::Code: return SchemeId::CodeSymbols;
    case Track::Keys: return SchemeId::KeysRandom;
  }
  return SchemeId::None;
}

inline constexpr std::array<WeaknessSubTab, 2> kWeaknessSubTabsEn = {
  WeaknessSubTab::Letters, WeaknessSubTab::Bigrams
};
inline constexpr std::array<WeaknessSubTab, 3> kWeaknessSubTabsZhQuanpin = {
  WeaknessSubTab::Keys, WeaknessSubTab::InitialsFinals, WeaknessSubTab::Syllables
};
inline constexpr std::array<WeaknessSubTab, 3> kWeaknessSubTabsZhShuangpin = {
  WeaknessSubTab::KeySlots, WeaknessSubTab::SpPairs, WeaknessSubTab::CrossChar
};
inline constexpr std::array<WeaknessSubTab, 3> kWeaknessSubTabsCode = {
  WeaknessSubTab::Symbols, WeaknessSubTab::Operators, WeaknessSubTab::Shift
};
inline constexpr std::array<WeaknessSubTab, 1> kWeaknessSubTabsKeys = {
  WeaknessSubTab::Keys
};

constexpr std::span<const WeaknessSubTab> weaknessSubTabsForTrack(Track track) noexcept {
  switch (track) {
    case Track::En: return kWeaknessSubTabsEn;
    case Track::ZhQuanpin: return kWeaknessSubTabsZhQuanpin;
    case Track::ZhShuangpin: return kWeaknessSubTabsZhShuangpin;
    case Track::Code: return kWeaknessSubTabsCode;
    case Track::Keys: return kWeaknessSubTabsKeys;
  }
  return {};
}

constexpr bool isValidWeaknessSubTab(Track track, WeaknessSubTab tab) noexcept {
  for (const auto allowed : weaknessSubTabsForTrack(track)) {
    if (allowed == tab) return true;
  }
  return false;
}

constexpr bool isValidWeaknessSubTab(std::string_view trackRaw, std::string_view tabRaw) noexcept {
  const auto track = parseTrack(trackRaw);
  const auto tab = parseWeaknessSubTab(tabRaw);
  return track.has_value() && tab.has_value() && isValidWeaknessSubTab(*track, *tab);
}

}  // namespace weakkey::v3

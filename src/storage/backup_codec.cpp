#include "storage/backup_codec.hpp"
#include "storage/stored_mode.hpp"
#include "storage/track_settings.hpp"

#include "core/adaptive_engine.hpp"
#include "core/canonical_v3.hpp"
#include "core/keyboard_layout.hpp"
#include "core/metrics_engine.hpp"
#include "core/training_policy.hpp"
#include "storage/mini_json.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <ratio>
#include <stdexcept>
#include <string_view>
#include <type_traits>
#include <set>
#include <tuple>
#include <unordered_set>
#include <utility>

namespace weakkey::storage {

json::Value settingsToJson(const core::AppSettings& settings);

namespace {

using namespace core;
using json::Value;
using Object = Value::Object;
using Array = Value::Array;

constexpr std::int64_t kMaxDateMs = 8640000000000000;
constexpr auto kAppName = "weakkey";
constexpr auto kLegacyApp = "WeakKey Native 1.1";

std::string isoDate(std::int64_t timestampMs) {
  if (timestampMs < -kMaxDateMs || timestampMs > kMaxDateMs) {
    throw std::range_error("Timestamp outside the WeakKey date range");
  }
  using namespace std::chrono;
  const sys_time<milliseconds> timestamp{milliseconds(timestampMs)};
  const auto date = floor<days>(timestamp);
  // Gregorian weekdays and dates repeat every 400 years. Reducing by that
  // period keeps std::chrono::year in range even for extended ISO years.
  const auto cycles = floor<duration<std::int64_t, std::ratio<146097 * 86400LL>>>(
      date.time_since_epoch());
  const year_month_day calendar{date - duration_cast<days>(cycles)};
  const auto year = static_cast<int>(calendar.year()) + 400 * cycles.count();
  const hh_mm_ss time{timestamp - date};
  char output[48];
  const auto month = static_cast<unsigned>(calendar.month());
  const auto day = static_cast<unsigned>(calendar.day());
  const auto hours = static_cast<int>(time.hours().count());
  const auto minutes = static_cast<int>(time.minutes().count());
  const auto seconds = static_cast<int>(time.seconds().count());
  const auto ms = static_cast<int>(time.subseconds().count());
  if (year >= 0 && year <= 9999) {
    std::snprintf(output, sizeof(output), "%04d-%02u-%02uT%02d:%02d:%02d.%03dZ",
                  static_cast<int>(year), month, day, hours, minutes, seconds, ms);
  } else {
    std::snprintf(output, sizeof(output), "%+07lld-%02u-%02uT%02d:%02d:%02d.%03dZ",
                  static_cast<long long>(year), month, day, hours, minutes, seconds, ms);
  }
  return output;
}

std::string exportedAt() {
  using namespace std::chrono;
  return isoDate(duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
}

const std::string* textField(const Value& value, std::string_view key) {
  const auto* field = value.find(key);
  return field ? field->string() : nullptr;
}

std::optional<double> numberField(const Value& value, std::string_view key) {
  const auto* field = value.find(key);
  return field && field->isNumber() ? std::optional<double>(field->number()) : std::nullopt;
}

bool validOptionalNumber(const Value& value, std::string_view key) {
  const auto* field = value.find(key);
  return !field || field->isNull() || field->isNumber();
}

std::optional<bool> eventFlag(const Value& value, std::string_view key, bool legacy) {
  const auto* field = value.find(key);
  if (!field) return std::nullopt;
  if (legacy && field->boolean()) return *field->boolean();
  if (!field->isNumber() || (field->number() != 0 && field->number() != 1)) return std::nullopt;
  return field->number() == 1;
}

bool stringList(const Value& value, std::vector<std::string>& result) {
  if (!value.array()) return false;
  for (const auto& entry : *value.array()) {
    if (!entry.string()) return false;
    result.push_back(*entry.string());
  }
  return true;
}

std::optional<int> indexField(const Value& value, std::string_view key) {
  const auto index = numberField(value, key);
  if (!index || *index < 0 || *index > std::numeric_limits<int>::max() ||
      *index != std::trunc(*index)) return std::nullopt;
  return static_cast<int>(*index);
}

std::u32string scalars(std::string_view text) {
  std::u32string result;
  while (!text.empty()) {
    const auto first = static_cast<unsigned char>(text.front());
    const unsigned n = first < 128 ? 1 : first < 224 ? 2 : first < 240 ? 3 : 4;
    auto scalar = tryDecodeSingleUtf8(text.substr(0, n));
    if (!scalar) throw std::runtime_error("Invalid UTF-8");
    result.push_back(*scalar);
    text.remove_prefix(n);
  }
  return result;
}

bool oneOf(std::string_view value, std::initializer_list<std::string_view> choices) {
  return std::find(choices.begin(), choices.end(), value) != choices.end();
}

bool validTrack(std::string_view id) { return v3::parseTrack(id).has_value(); }
bool validScheme(std::string_view id) {
  return v3::parseSchemeId(id).has_value();
}
bool validFreq(std::string_view id) { return oneOf(id, {"general","auto","bank_only"}); }

template<class T>
bool readItems(const Value* items, std::vector<T>& out) {
  if (!items || !items->array()) return false;
  for (const auto& item : *items->array()) {
    if (!item.object()) return false;
    out.push_back({json::stringify(item)});
  }
  return true;
}

template<class T>
Array writeItems(const std::vector<T>& items) {
  Array out;
  for (const auto& item : items) out.push_back(json::parse(item.json, {}, true));
  return out;
}

// Ranges use scalar offsets. Preserve annotations and legacy start/end-only records.
bool validRanges(const Value* list, std::size_t size, std::string_view parts) {
  if(!list || !list->array() || list->array()->size()>50000) return false;
  std::size_t previous=0;
  for(const auto& row:*list->array()) {
    const auto start=indexField(row,"start"), end=indexField(row,"end"), length=indexField(row,"length");
    if(!start || (row.find("end") && !end) || (row.find("length") && !length)) return false;
    const auto lo=static_cast<std::size_t>(*start);
    if(lo<previous || lo>=size || (!end && !length)) return false;
    const auto hi=end?static_cast<std::size_t>(*end):lo+static_cast<std::size_t>(*length);
    if(hi<=lo || hi>size || (length && hi-lo!=static_cast<std::size_t>(*length))) return false;
    if(row.find("word") && !indexField(row,"word")) return false;
    if(row.find("syllable") && !textField(row,"syllable")) return false;
    if(!parts.empty()) {
      if(!end || (row.find("holdout") && !row.find("holdout")->boolean()) ||
         (row.find("availableWords") && !indexField(row,"availableWords")) ||
         (row.find("verifyKey") && !textField(row,"verifyKey"))) return false;
      if(row.find("part")) {
        auto part=textField(row,"part");
        if(!part || part->size()!=1 || parts.substr(lo,hi-lo).find_first_not_of(*part)!=std::string_view::npos) return false;
      }
    }
    previous=hi;
  }
  return true;
}

bool readMetadata(const Value& v, SessionRecord& s) {
  const auto* track = textField(v,"track");
  const auto* scheme = textField(v,"schemeId");
  const auto* source = textField(v,"source");
  const auto* display = textField(v,"displayText");
  auto offset = numberField(v,"utcOffsetMin"), seed = numberField(v,"seed");
  auto schemeVer = indexField(v,"schemeVersion"), policy = indexField(v,"policyVersion");
  auto probe = indexField(v,"probeVersion");
  if (!track || !scheme || !v3::isValidTrackScheme(*track, *scheme) ||
      !source || !oneOf(*source, {"builtin","installed","sandbox","temporary","legacy"}) ||
      !schemeVer || !policy || !probe || !display || !offset || std::abs(*offset) > 1440 ||
      *offset != std::trunc(*offset) || !seed || std::abs(*seed) > 9007199254740991. ||
      *seed != std::trunc(*seed) || !readItems(v.find("units"), s.units) ||
      !readItems(v.find("probePlan"), s.probePlan)) return false;
  for (auto key : {"layout","focus","cold","manual","drill","pos","pace","paceKeep"})
    if (!v.find(key)) return false;
  const auto nullable = [&](const char* key, auto& field) {
    const auto* item = v.find(key);
    if (!item || (!item->string() && !item->isNull())) return false;
    if (item->string()) field = *item->string();
    return true;
  };
  if (!nullable("bankId", s.bankId) || !nullable("bankHash", s.bankHash)) return false;
  s.track = *track;
  s.schemeId = *scheme;
  s.schemeVersion = *schemeVer;
  s.source = *source;
  s.displayText = *display;
  s.utcOffsetMin = static_cast<int>(*offset);
  s.seed = static_cast<std::int64_t>(*seed);
  s.policyVersion = *policy;
  s.probeVersion = *probe;
  if (auto* legacy = v.find("legacy")) s.legacyJson = json::stringify(*legacy);
  return true;
}

bool validEntry(const Value& entry, bool zh) {
  const auto nonempty = [](const Value& v) {
    return v.string() && v.string()->find_first_not_of(" \t\r\n\f\v") != std::string::npos;
  };
  bool hasWord = false;
  for (auto key : {"w","word","text"})
    if (const auto* v = entry.find(key); v && nonempty(*v)) hasWord = true;
  if (!hasWord) return false;
  for (auto key : {"weight","count"}) {
    const auto* v = entry.find(key);
    if (v && (!v->isNumber() || !std::isfinite(v->number()) || v->number() <= 0)) return false;
  }
  if (zh) {
    for (auto key : {"pinyin","syllables"}) {
      const auto* v = entry.find(key);
      if (!v || nonempty(*v)) continue;
      if (!v->array() || v->array()->empty() || !std::all_of(v->array()->begin(), v->array()->end(), nonempty))
        return false;
    }
  }
  return true;
}

WordBankRecord readBank(const Value& v) {
  WordBankRecord b;
  const auto text = [&](const char* key) {
    const auto* field = textField(v, key);
    if (!field || field->empty()) throw std::runtime_error("Invalid bank text");
    return *field;
  };
  const auto integer = [&](const char* key) {
    auto n = indexField(v, key);
    if (!n) throw std::runtime_error("Invalid bank integer");
    return *n;
  };
  b.id = text("id");
  b.hash = text("hash");
  b.name = text("name");
  b.lang = text("lang");
  b.kind = text("kind");
  b.freqMode = text("freqMode");
  b.revision = integer("revision");
  b.normalizerVersion = integer("normalizerVersion");
  b.tokenizerVersion = integer("tokenizerVersion");
  b.tokenCount = integer("tokenCount");
  auto time = numberField(v,"createdAt");
  const auto* sandbox = v.find("sandbox");
  if (!time || *time < 0 || *time > kMaxDateMs || *time != std::trunc(*time) ||
      !sandbox || !sandbox->boolean() || !oneOf(b.kind, {"list","corpus"}) ||
      !validFreq(b.freqMode) || !readItems(v.find("entries"), b.entries) || b.entries.size() > 100000)
    throw std::runtime_error("Invalid word bank");
  for (const auto& entry : *v.find("entries")->array())
    if (!validEntry(entry, b.lang == "zh")) throw std::runtime_error("Invalid word bank entry");
  b.createdAt = static_cast<std::int64_t>(*time);
  b.sandbox = *sandbox->boolean();
  return b;
}

Value bankJson(const WordBankRecord& b) {
  return Object{{"id",b.id},{"hash",b.hash},{"name",b.name},{"lang",b.lang},{"kind",b.kind},
    {"revision",b.revision},{"createdAt",b.createdAt},{"normalizerVersion",b.normalizerVersion},
    {"tokenizerVersion",b.tokenizerVersion},{"tokenCount",b.tokenCount},{"freqMode",b.freqMode},
    {"sandbox",b.sandbox},{"entries",writeItems(b.entries)}};
}

std::optional<KeystrokeEvent> readEvent(const Value& value, std::u32string_view text, bool legacy, bool v3) {
  const auto pos = indexField(value, "p");
  const auto* target = textField(value, "t");
  const auto* key = textField(value, "k");
  const auto expected = target ? tryDecodeSingleUtf8(*target) : std::nullopt;
  const auto typed = key ? tryDecodeSingleUtf8(*key) : std::nullopt;
  const auto ts = numberField(value, "ts");
  const auto ok = eventFlag(value, "ok", legacy);
  const auto ft = eventFlag(value, "ft", legacy);
  const auto bs = eventFlag(value, "bs", legacy);
  if (!pos || static_cast<std::size_t>(*pos) >= text.size() || !expected ||
      *expected != text[static_cast<std::size_t>(*pos)] || !typed || !ok || !ft || !bs ||
      !ts || *ts < 0 || *ts > std::numeric_limits<int>::max() - 0.5 ||
      !validOptionalNumber(value, "dt") || !validOptionalNumber(value, "lat")) return std::nullopt;
  const auto dt = numberField(value, "dt").value_or(0.0);
  const auto lat = numberField(value, "lat");
  if (dt < 0 || (lat && *lat < 0)) return std::nullopt;
  KeystrokeEvent event{*pos, *expected, *typed, *ok, *ft, *bs, dt, lat, *ts};
  event.nullDt = !numberField(value, "dt");
  if (v3 && value.find("sh")) {
    const auto* side = textField(value, "sh");
    if (!side || !oneOf(*side, {"L","R","Unknown"})) return std::nullopt;
    event.shift = *side == "L" ? ShiftSide::L : *side == "R" ? ShiftSide::R : ShiftSide::Unknown;
  }
  if (v3 && value.find("up")) {
    event.upMs = numberField(value, "up");
    if (!event.upMs || *event.upMs < *ts) return std::nullopt;
  }
  return event;
}

std::optional<SessionRecord> readSession(const Value& value, bool legacy, bool custom, bool v3 = false) {
  const auto* id = textField(value, "id");
  const auto* text = textField(value, v3 ? "targetKeys" : "text");
  const auto keys = text ? scalars(*text) : std::u32string{};
  const auto* parts = textField(value, "parts");
  const auto* events = value.find("events");
  const auto timestamp = numberField(value, "startedAt");
  const auto* raw = textField(value, "mode");
  const auto mode = raw ? tryParseMode(*raw) : std::nullopt;
  if (!mode || (*mode == Mode::Custom) != custom || (*mode == Mode::Affix && !v3) || !id || id->empty() || !text || text->empty() ||
      !parts || ((v3 || !parts->empty()) && parts->size() != keys.size()) ||
      !events || !events->array() || !timestamp || *timestamp != std::trunc(*timestamp) ||
      (!legacy && !v3 && *timestamp < 0) || std::abs(*timestamp) > kMaxDateMs ||
      !validOptionalNumber(value, "pace") || !validOptionalNumber(value, "paceKeep")) return std::nullopt;

  if ((!v3 && ((custom && keys.size() > kMaxCustomChars) ||
      !std::all_of(text->begin(), text->end(), [](char c) { return c >= ' ' && c <= '~'; }))) ||
      parts->find_first_not_of(v3 ? "ptec" : custom ? "c" : "pte") != std::string::npos) return std::nullopt;
  SessionRecord session;
  if (v3) {
    if (*raw == "practice" || !validRanges(value.find("units"),keys.size(),{}) ||
        !validRanges(value.find("probePlan"),keys.size(),*parts) || !readMetadata(value, session)) return std::nullopt;
  } else {
    session.displayText = *text;
    if (custom) session.source = "temporary";
  }
  session.id = *id;
  session.mode = *mode;
  if (const auto* field = value.find("layout")) {
    const auto layout = field->string() ? tryParseLayout(*field->string()) : std::nullopt;
    if (!layout) return std::nullopt;
    session.layout = *layout;
  }
  session.startedAtMs = static_cast<std::int64_t>(*timestamp);
  session.text = *text;
  session.parts = parts->empty() ? std::string(keys.size(), custom ? 'c' : 'p') : *parts;
  if (const auto* focus = value.find("focus"); focus && !stringList(*focus, session.focus)) return std::nullopt;
  const auto readBool = [&](std::string_view name, bool& destination) {
    const auto* field = value.find(name);
    if (!field) return true;
    if (field->boolean()) destination = *field->boolean();
    else if (legacy && field->isNumber()) destination = field->number() != 0.0;
    else return false;
    return true;
  };
  if (!readBool("cold", session.cold) || !readBool("manual", session.manual) ||
      !readBool("drill", session.drill)) return std::nullopt;
  session.pace = numberField(value, "pace");
  session.paceKeep = numberField(value, "paceKeep");
  if (legacy && session.pace && (*session.pace <= 0 || *session.pace > 1000)) session.pace.reset();
  if (session.paceKeep && (*session.paceKeep < 0 || *session.paceKeep > 1)) {
    if (!legacy) return std::nullopt;
    session.paceKeep = std::clamp(*session.paceKeep, 0.0, 1.0);
  }
  session.events.reserve(events->array()->size());
  int correct = 0;
  for (const auto& element : *events->array()) {
    auto event = readEvent(element, keys, legacy, v3);
    if (!event) return std::nullopt;
    if (event->ok && !event->isBackspace) ++correct;
    session.events.push_back(*event);
  }
  const auto pos = indexField(value, "pos");
  if (value.find("pos") && (!pos || (!legacy && static_cast<std::size_t>(*pos) > keys.size()))) return std::nullopt;
  session.pos = std::min(pos.value_or(correct), static_cast<int>(keys.size()));
  return session;
}

std::optional<BackupPreferences> readPreferences(const Value& v) {
  if (!v.object()) return std::nullopt;
  BackupPreferences p;
  if (v.find("targetAcc")) {
    p.targetAcc = indexField(v, "targetAcc");
    if (!p.targetAcc || *p.targetAcc < 90 || *p.targetAcc > 99) return std::nullopt;
  }
  if (v.find("sessionLen")) {
    p.sessionLen = indexField(v, "sessionLen");
    if (!p.sessionLen || *p.sessionLen < 10 || *p.sessionLen > 200) return std::nullopt;
  }
  if (const auto* pace = v.find("paceOn")) {
    if (!pace->boolean()) return std::nullopt;
    p.paceOn = *pace->boolean();
  }
  if (const auto* layout = v.find("layout")) {
    if (!layout->string() || !(p.layout = tryParseLayout(*layout->string()))) return std::nullopt;
  }
  if (const auto* range = v.find("statsRange")) {
    if (!range->string() || !(p.statsRange = tryParseStatsRange(*range->string()))) return std::nullopt;
  }
  if (const auto* manual = v.find("manual")) {
    if (!manual->object()) return std::nullopt;
    if (const auto* letters = manual->find("letter"); letters && !stringList(*letters, p.manualLetter.emplace()))
      return std::nullopt;
    if (const auto* pairs = manual->find("bigram"); pairs && !stringList(*pairs, p.manualBigram.emplace()))
      return std::nullopt;
  }
  auto extras = *v.object();
  for (auto key : {"targetAcc","sessionLen","paceOn","layout","statsRange","manual"}) extras.erase(key);
  auto field = [&](const char* key, auto& attr) {
    if (!v.find(key)) return true;
    if (!textField(v,key)) return false;
    attr = *textField(v,key);
    extras.erase(key);
    return true;
  };
  if ((v.find("activeBankHash") && !textField(v,"activeBankHash")) || !field("track",p.track) ||
      !field("schemeId",p.schemeId) ||
      !field("activeBankId",p.activeBankId) ||
      !field("freqMode",p.freqMode) ||
      !field("rubyLayout",p.rubyLayout) ||
      !field("hintMode",p.hintMode) ||
      !field("statsTab",p.statsTab)) return std::nullopt;
  if (p.statsTab == "letters" || p.statsTab == "bigrams") p.statsTab = "weakness";
  if (p.track && !p.track->empty() && !validTrack(*p.track)) { p.track.reset(); p.schemeId.reset(); p.activeBankId.reset(); }
  if ((p.track && !validTrack(*p.track)) || (p.schemeId && !validScheme(*p.schemeId)) ||
      (p.freqMode && !validFreq(*p.freqMode)) ||
      (p.rubyLayout && !oneOf(*p.rubyLayout, {"pinyin_top","hanzi_top"})) ||
      (p.hintMode && !oneOf(*p.hintMode, {"always","smart_fade","error_only"})) ||
      (p.statsTab && !oneOf(*p.statsTab, {"overview","trend","weakness","errors","records"})))
    return std::nullopt;
  if (!extras.empty()) p.extraJson = json::stringify(extras);
  return p;
}

Value preferencesJson(const BackupPreferences& p) {
  Object obj, manual;
  if (!p.extraJson.empty()) {
    const auto extra = json::parse(p.extraJson, {}, true);
    if (!extra.object()) throw std::runtime_error("Invalid preference metadata");
    obj = *extra.object();
  }
  if (p.track) obj["track"] = *p.track;
  if (p.schemeId) obj["schemeId"] = *p.schemeId;
  if (p.activeBankId) obj["activeBankId"] = *p.activeBankId;
  if (p.freqMode) obj["freqMode"] = *p.freqMode;
  if (p.rubyLayout) obj["rubyLayout"] = *p.rubyLayout;
  if (p.hintMode) obj["hintMode"] = *p.hintMode;
  if (p.statsTab) obj["statsTab"] = *p.statsTab;

  if (p.targetAcc) obj["targetAcc"] = *p.targetAcc;
  if (p.sessionLen) obj["sessionLen"] = *p.sessionLen;
  if (p.paceOn) obj["paceOn"] = *p.paceOn;
  if (p.layout) obj["layout"] = layoutToString(*p.layout);
  if (p.statsRange) obj["statsRange"] = statsRangeToString(*p.statsRange);
  if (p.manualLetter) manual["letter"] = Array(p.manualLetter->begin(), p.manualLetter->end());
  if (p.manualBigram) manual["bigram"] = Array(p.manualBigram->begin(), p.manualBigram->end());
  if (!manual.empty()) obj["manual"] = std::move(manual);
  return obj;
}

Value optionalNumber(std::optional<double> value) {
  return value ? Value(*value) : Value{};
}

bool hasDeltaTime(std::size_t sequence, const KeystrokeEvent& event) {
  // The native record uses zero for the first event's absent interval.
  return !event.nullDt && (sequence != 0 || event.dtMs != 0.0);
}

Value sessionJson(const SessionRecord& session, bool v3 = true) {
  Array events;
  events.reserve(session.events.size());
  for (std::size_t i = 0; i < session.events.size(); ++i) {
    const auto& event = session.events[i];
    Object row{
        {"p", event.pos}, {"t", utf8FromCodepoint(event.target)}, {"k", utf8FromCodepoint(event.typed)},
        {"ok", static_cast<int>(event.ok)}, {"ft", static_cast<int>(event.firstTry)},
        {"bs", static_cast<int>(event.isBackspace)}, {"dt", !event.nullDt ? Value(event.dtMs) : Value{}},
        {"lat", optionalNumber(event.latMs)}, {"ts", event.tsMs}};
    if (v3 && event.shift) row["sh"] = *event.shift == ShiftSide::L ? "L" :
                                      *event.shift == ShiftSide::R ? "R" : "Unknown";
    if (v3 && event.upMs) row["up"] = *event.upMs;
    events.emplace_back(std::move(row));
  }
  Object out{{"id", session.id}, {"mode", modeToString(session.mode)}, {"layout", layoutToString(session.layout)},
      {"startedAt", session.startedAtMs}, {"text", session.text}, {"parts", session.parts},
      {"focus", Array(session.focus.begin(), session.focus.end())}, {"cold", session.cold},
      {"manual", session.manual}, {"drill", session.drill}, {"pos", session.pos},
      {"events", std::move(events)}, {"pace", optionalNumber(session.pace)},
      {"paceKeep", optionalNumber(session.paceKeep)}};
  if (v3) {
    out.erase("text");
    out["targetKeys"] = session.text;
    out["displayText"] = session.displayText.empty() ? session.text : session.displayText;
    out["track"] = session.track;
    out["schemeId"] = session.schemeId;
    out["schemeVersion"] = session.schemeVersion;
    out["bankId"] = session.bankId ? Value(*session.bankId) : Value{};
    out["bankHash"] = session.bankHash ? Value(*session.bankHash) : Value{};
    out["source"] = session.source;
    out["units"] = writeItems(session.units);
    out["probePlan"] = writeItems(session.probePlan);
    out["utcOffsetMin"] = session.utcOffsetMin;
    out["seed"] = session.seed;
    out["policyVersion"] = session.policyVersion;
    out["probeVersion"] = session.probeVersion;
    out["mode"] = storedMode(session);
    if (const auto legacy = storedLegacy(session); !legacy.empty()) out["legacy"] = json::parse(legacy, {}, true);
  }
  return out;
}

Value kindCounts(const std::map<ErrorKind, int>& counts) {
  Object result;
  for (const auto& [kind, count] : counts) result.emplace(errorKindToString(kind), count);
  return result;
}

Value sessionSummaryJson(const SessionRecord& session, const SessionSummary& sum) {
  return Object{
      {"id", session.id}, {"mode", modeToString(session.mode)}, {"layout", layoutToString(session.layout)}, {"started_at", isoDate(session.startedAtMs)},
      {"focus", Array(session.focus.begin(), session.focus.end())}, {"manual", session.manual},
      {"cold", session.cold}, {"drill", session.drill}, {"chars_total", static_cast<std::int64_t>(session.text.size())},
      {"chars_done", session.pos}, {"pace_wpm", optionalNumber(session.pace)},
      {"pace_keep", optionalNumber(session.paceKeep)}, {"wpm", sum.wpm}, {"activeWpm", sum.activeWpm},
      {"acc", sum.acc}, {"probeWpm", optionalNumber(sum.probeWpm)}, {"probeAcc", optionalNumber(sum.probeAcc)},
      {"probeChars", sum.probeChars}, {"cv", sum.cv}, {"rhythmIqr", sum.rhythmIqr}, {"hesitations", sum.hesitations},
      {"medIn", sum.medIn}, {"meanLat", sum.meanLat}, {"keys", sum.keys}, {"ok", sum.ok},
      {"errors", sum.errors}, {"backspaces", sum.backspaces}, {"chars", sum.chars},
      {"durationMs", sum.durationMs}, {"preErrLat", optionalNumber(sum.preErrLat)}, {"preErrN", sum.preErrN},
      {"maxStreak", sum.maxStreak}, {"inLat", optionalNumber(sum.inLat)}, {"startLat", optionalNumber(sum.startLat)},
      {"startN", sum.startN}, {"kinds", kindCounts(sum.kinds)}};
}

double roundFixed(double number, int digits) {
  if (!std::isfinite(number)) return 0.0;
  const double scale = std::pow(10.0, digits);
  return std::round(number * scale) / scale;
}

Value rounded(std::optional<double> value, int digits) {
  return value ? Value(roundFixed(*value, digits)) : Value{};
}

struct StatRow {
  double impact = 0.0;
  std::string key;
  Value json;
};

template <typename Impact>
StatRow statRow(const std::string& key, const RawKeyStat& stats, const Impact* impact) {
  Object item{{"key", key}, {"n", stats.n}, {"errors", stats.err},
      {"err_rate", roundFixed(stats.errRate(), 4)}, {"mean_latency_ms", rounded(stats.meanLat(), 1)},
      {"latency_n", stats.latN}, {"word_initial_latency_ms", rounded(stats.wordInitialLat(), 1)},
      {"expected_latency_ms", nullptr}, {"smoothed_latency_excess_ms", nullptr},
      {"excess_ms", nullptr}, {"impact_s_per_1000_words", nullptr}};
  double score = 0.0;
  if (impact) {
    item["expected_latency_ms"] = rounded(impact->exp, 1);
    item["smoothed_latency_excess_ms"] = rounded(impact->exLatSigned, 1);
    item["excess_ms"] = roundFixed(impact->excess, 1);
    score = roundFixed(impact->impact / 1000.0, 3);
    item["impact_s_per_1000_words"] = score;
    if constexpr (std::is_same_v<Impact, BigramImpact>) {
      item["category"] = categoryToString(impact->cat);
      item["english_per_1000_words"] = impact->freq;
    }
  }
  return {score, key, std::move(item)};
}

char charAt(const std::string& text, int pos) {
  const auto index = static_cast<std::size_t>(pos);
  return index < text.size() ? text[index] : '\0';
}

template <typename Key>
class KeyOrder {
 public:
  void add(const Key& key) {
    if (seen_.insert(key).second) order_.push_back(key);
  }
  const std::vector<Key>& keys() const { return order_; }

 private:
  std::set<Key> seen_;
  std::vector<Key> order_;
};

struct ExportOrder {
  KeyOrder<char> letters;
  KeyOrder<std::string> bigrams;
  KeyOrder<ConfusionKey> confusions;

  explicit ExportOrder(const std::vector<SessionRecord>& sessions) {
    for (const auto& s : sessions) {
      if (!isEnBaselineSession(s) || !trainingPolicy(s).contributesImpact) continue;
      for (const auto& e : s.events) {
        if (e.isBackspace) continue;
        if (!e.ok) confusions.add({e.target, e.typed});
        if (!e.firstTry) continue;
        letters.add(e.target);
        const char prev = charAt(s.text, e.pos - 1);
        if (MetricsEngine::isInWordTransition(prev, e.target)) bigrams.add({prev, e.target});
        const char next = charAt(s.text, e.pos + 1);
        if (!e.ok && isLowerLetter(e.target) && isLowerLetter(next) &&
            KeyboardLayout::classifyError(s.text, e.pos, e.typed, s.layout) == ErrorKind::Ahead) {
          bigrams.add({e.target, next});
        }
      }
    }
  }
};

template <typename Key, typename Impact>
Value statList(KeyOrder<Key> order, const std::map<Key, RawKeyStat>& raw, int minimum,
               const std::map<Key, Impact>& impact) {
  for (const auto& [key, stat] : raw) order.add(key);
  std::vector<StatRow> rows;
  for (const auto& key : order.keys()) {
    const auto sample = raw.find(key);
    if (sample == raw.end() || sample->second.n < minimum) continue;
    const auto it = impact.find(key);
    const auto* item = it == impact.end() ? nullptr : &it->second;
    if constexpr (std::is_same_v<Key, char>) rows.push_back(statRow(KeyboardLayout::encodeChar(static_cast<unsigned char>(key)), sample->second, item));
    else rows.push_back(statRow(key, sample->second, item));
  }
  std::stable_sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) {
    return a.impact != b.impact ? a.impact > b.impact : a.key < b.key;
  });
  Array result;
  result.reserve(rows.size());
  for (auto& row : rows) result.push_back(std::move(row.json));
  return result;
}

Value confusionJson(KeyOrder<ConfusionKey> order, const AggregateStats& aggregate) {
  for (const auto& [key, count] : aggregate.confusions) order.add(key);
  auto keys = order.keys();
  std::erase_if(keys, [&](const auto& key) { return !aggregate.confusions.contains(key); });
  std::stable_sort(keys.begin(), keys.end(), [&](const auto& a, const auto& b) {
    return aggregate.confusions.at(a) > aggregate.confusions.at(b);
  });
  Array result;
  for (const auto& key : keys) {
    const auto meta = aggregate.confMeta.find(key);
    Object relations;
    KeyRelation dominant = KeyRelation::Unknown;
    int most = 0;
    if (meta != aggregate.confMeta.end()) {
      for (const auto& [relation, count] : meta->second.relations) {
        relations[relationToString(relation)] = count;
        if (count > most) { most = count; dominant = relation; }
      }
    }
    result.emplace_back(Object{{"target", KeyboardLayout::encodeChar(static_cast<unsigned char>(key.target))},
        {"typed", KeyboardLayout::encodeChar(key.typed)}, {"count", aggregate.confusions.at(key)},
        {"relation", relationToString(dominant)}, {"relations", std::move(relations)},
        {"ahead", meta == aggregate.confMeta.end() ? 0 : meta->second.ahead}});
  }
  return result;
}

Value focusStatusJson(Mode mode, const std::vector<SessionRecord>& sessions, const ImpactModel& impact) {
  constexpr std::array names{"active", "done", "rest", "past"};
  Object result;
  for (const auto& [key, item] : AdaptiveEngine::computeFocusStatus(mode, sessions, impact)) {
    result.emplace(key, Object{{"status", names.at(static_cast<std::size_t>(item.status))},
        {"run", item.run}, {"since", item.since}, {"startImpact", optionalNumber(item.startImpact)},
        {"impact", item.impact}, {"startExcess", optionalNumber(item.startExcess)},
        {"excess", item.excess}, {"excluded", item.excluded}});
  }
  return result;
}

void appendCsvCell(std::string& out, std::string_view cell) {
  const auto start = cell.find_first_not_of(" \t\r\n");
  std::string escaped;
  if ((!cell.empty() && (cell.front() == '\t' || cell.front() == '\r' || cell.front() == '\n')) ||
      (start != cell.npos && std::string_view("=+-@").find(cell[start]) != cell.npos)) {
    escaped = "'";
    escaped.append(cell);
    cell = escaped;
  }
  if (cell.find_first_of("\",\r\n") == std::string_view::npos) {
    out.append(cell);
    return;
  }
  out += '"';
  for (const char ch : cell) {
    if (ch == '"') out += '"';
    out += ch;
  }
  out += '"';
}

std::string csvNumber(std::optional<double> value) {
  return value && std::isfinite(*value) ? json::formatNumber(*value) : "";
}

} // namespace

BackupPreferences BackupPreferences::fromSettings(const AppSettings& settings) {
  return {settings.targetAcc, settings.len, settings.paceOn, settings.layout, settings.statsRange,
          settings.manualLetter, settings.manualBigram, settings.track, settings.schemeId,
          settings.activeBankId, settings.freqMode, settings.rubyLayout, settings.hintMode,
          oneOf(settings.statsTab, {"letters","bigrams"}) ? "weakness" : settings.statsTab,
          json::stringify(portableSettingsJson(settings))};
}

void BackupPreferences::applyTo(AppSettings& settings) const {
  if (track) settings.track = *track;
  if (schemeId) settings.schemeId = *schemeId;
  if (activeBankId) {settings.activeBankId = *activeBankId;settings.activeBankHash.clear();}
  const auto extra = extraJson.empty() ? Value{Object{}} : json::parse(extraJson);
  readTrackSettings(settings, extra);
  // Pasted text is never part of a backup, so its mode cannot be resumed.
  for (auto& [id, prefs] : settings.trackPrefs) if (prefs.mode == Mode::Custom) prefs.mode = Mode::Letter;
  if (extra.find("trackPrefs") && settings.trackPrefs.contains(settings.family())) settings.restoreTrack();
  if (!settings.allowsMode(settings.mode) || settings.mode == Mode::Custom) settings.mode = Mode::Letter;
  // The shared fields describe the active track and win over its remembered preferences.
  if (freqMode) settings.freqMode = *freqMode;
  if (rubyLayout) settings.rubyLayout = *rubyLayout;
  if (hintMode) settings.hintMode = *hintMode;
  if (statsTab) settings.statsTab = *statsTab;
  if (targetAcc) settings.targetAcc = *targetAcc;
  if (sessionLen) settings.len = *sessionLen;
  if (paceOn) settings.paceOn = *paceOn;
  if (layout) settings.layout = *layout;
  if (statsRange) settings.statsRange = *statsRange;
  if (manualLetter) settings.manualLetter = *manualLetter;
  if (manualBigram) settings.manualBigram = *manualBigram;
  if (!extraJson.empty()) readPortableSettings(settings, extra);
  settings.rememberTrack();
}

ImportResult BackupCodec::parseBackupJson(std::string_view jsonText) {
  using Code = BackupErrorCode;
  const auto fail = [](Code code, std::string param = {}) {
    ImportResult error;
    error.errorCode = code;
    error.errorParam = std::move(param);
    return error;
  };
  if (jsonText.size() > kMaxFileBytes) return fail(Code::FileTooLarge, std::to_string(kMaxFileBytes));
  ImportResult result;
  std::size_t sessionCount = 0, eventCount = 0, units = 0, entries = 0;
  try {
    // Enforce limits while parsing, before allocating unbounded arrays.
    const auto root = json::parse(jsonText, [&](std::size_t depth, std::string_view name, std::size_t index) {
      if (depth == 0 || name == "sessions" || name == "custom_sessions") {
        if (++sessionCount > kMaxSessions) throw Code::TooManySessions;
      } else if (name == "events") {
        if (index >= kMaxEventsPerSession || ++eventCount > kMaxEvents) throw Code::TooManyEvents;
      } else if (name == "units" || name == "probePlan") {
        if (index >= 50000 || ++units > kMaxEvents) throw Code::FileTooLarge;
      } else if (name == "entries") {
        if (++entries > 100000) throw Code::FileTooLarge;
      } else if (index >= kMaxEvents) {
        throw Code::FileTooLarge;
      }
    }, true);
    const auto* type = textField(root, "type");
    if ((type && *type == "summary") || root.find("overall") || root.find("impact_model") || root.find("field_docs"))
      return fail(Code::SummaryFile);

    const auto* version = root.find("version");
    if (!version && !root.array()) return fail(Code::InvalidEnvelope, "version");
    if (version && (!version->isNumber() || (version->number() != 1 && version->number() != 2 && version->number() != 3)))
      return fail(Code::UnsupportedVersion, json::stringify(*version));
    if (const auto* app = root.find("app"); app && (!app->string() ||
        (*app->string() != kAppName && *app->string() != kLegacyApp)))
      return fail(Code::UnsupportedApp, app->string() ? *app->string() : "");
    const bool legacy = !version || version->number() == 1;
    if (root.find("schema_revision") && indexField(root, "schema_revision").value_or(0) < 1)
      return fail(Code::InvalidEnvelope, "schema_revision");
    for (const auto* name : {"app_version", "exported_at"}) {
      if (root.find(name) && !textField(root, name)) return fail(Code::InvalidEnvelope, name);
    }
    const auto* wrapped = root.find("sessions");
    const auto* records = wrapped ? wrapped->array() : root.array();
    if (!records) return fail(Code::InvalidEnvelope, "sessions");
    const auto* ext = root.find("extensions");
    if (ext && !ext->object()) return fail(Code::InvalidEnvelope, "extensions");
    const bool v3 = version && version->number() == 3;
    if (ext) {
      Object unknown;
      for (const auto& [key,item] : *ext->object()) {
        if (v3 && key == "custom_sessions") return fail(Code::InvalidEnvelope);
        if (!v3 && oneOf(key, {"custom_sessions","preferences"})) continue;
        unknown.emplace(key,item);
      }
      if (!unknown.empty()) result.extensionsJson = json::stringify(unknown);
    }
    if (v3) {
      const auto* banks = root.find("word_banks");
      const auto* settings = root.find("settings");
      if (!textField(root,"app") || *textField(root,"app") != kAppName ||
          indexField(root,"schema_revision") != 1 || !textField(root,"exported_at") ||
          !textField(root,"app_version") || !banks || !banks->array() || !settings)
        return fail(Code::InvalidEnvelope);
      if (json::stringify(*banks).size() > 16 * 1024 * 1024) return fail(Code::FileTooLarge);
      for (const auto& bank : *banks->array()) result.wordBanks.push_back(readBank(bank));
      result.preferences = readPreferences(*settings);
      if (!result.preferences) return fail(Code::InvalidPreferences);
      if (const auto* clocks = root.find("clockWatermarks")) {
        if (!clocks->object()) return fail(Code::InvalidEnvelope);
        for (const auto& [key,item] : *clocks->object())
          result.clockWatermarks.push_back({key,json::stringify(item)});
      }
    }
    const auto* custom = !v3 && ext ? ext->find("custom_sessions") : nullptr;
    if (custom && !custom->array()) return fail(Code::InvalidEnvelope, "custom_sessions");
    if (const auto* prefs = !v3 && ext ? ext->find("preferences") : nullptr) {
      result.preferences = readPreferences(*prefs);
      if (!result.preferences) return fail(Code::InvalidPreferences);
    }
    std::unordered_set<std::string> seen;
    const auto read = [&](const Array& entries, bool isCustom) {
      for (const auto& entry : entries) {
        const auto* track=textField(entry,"track");
        if(v3 && track && !track->empty() && !validTrack(*track)) {++result.unknownTracksSkipped; continue;}
        const auto* mode = textField(entry, "mode");
        const bool bareCustom = (legacy || v3) && mode && *mode == "custom";
        if (auto session = readSession(entry, legacy, isCustom || bareCustom, v3)) {
          if (v3) restoreMode(*session);
          auto& rows = seen.insert(session->id).second ? result.sessions : result.duplicates;
          rows.push_back(std::move(*session));
        } else {
          ++result.invalidSkipped;
        }
      }
    };
    read(*records, false);
    if (custom) read(*custom->array(), true);
    std::stable_sort(result.sessions.begin(), result.sessions.end(), [](const auto& a, const auto& b) {
      return std::tie(a.startedAtMs, a.id) < std::tie(b.startedAtMs, b.id);
    });
    result.totalParsed = static_cast<int>(result.sessions.size());
    if (v3 && result.invalidSkipped) return fail(Code::InvalidEnvelope, "sessions");
    if (result.sessions.empty() && !v3) result.errorCode = Code::NoValidSessions;
  } catch (Code code) {
    const auto limit = code == Code::TooManySessions ? kMaxSessions :
                       code == Code::FileTooLarge ? kMaxFileBytes :
                       eventCount > kMaxEvents ? kMaxEvents : kMaxEventsPerSession;
    return fail(code, std::to_string(limit));
  } catch (const std::runtime_error& error) {
    return fail(Code::InvalidJson, error.what());
  }
  return result;
}

std::string BackupCodec::encodeWordBank(const WordBankRecord& bank) {
  auto value = bankJson(bank);
  readBank(value);
  return json::stringify(value);
}

WordBankRecord BackupCodec::decodeWordBank(std::string_view text) {
  return readBank(json::parse(text, {}, true));
}

std::string BackupCodec::exportBackupJson(const std::vector<SessionRecord>& sessions,
                                          const std::optional<BackupPreferences>& preferences,
                                          const BackupExtras& extras) {
  if (sessions.size() > kMaxSessions) throw std::runtime_error("Backup exceeds 10000 sessions");
  std::size_t events = 0, units = 0;
  for (const auto& s : sessions) {
    if(s.units.size()>50000 || s.probePlan.size()>50000 ||
       (units+=s.units.size()+s.probePlan.size())>kMaxEvents)
      throw std::runtime_error("Backup exceeds diagnostic limits (50000 per array, 500000 total)");
    if (s.events.size() > kMaxEventsPerSession) throw std::runtime_error("Session exceeds 25000 events");
    if ((events += s.events.size()) > kMaxEvents) throw std::runtime_error("Backup exceeds 500000 events");
  }
  Array records, banks;
  for (const auto& session : sessions) records.push_back(sessionJson(session));
  std::size_t count = 0;
  for (const auto& bank : extras.wordBanks) {
    if ((count += bank.entries.size()) > 100000) throw std::runtime_error("Too many bank entries");
    banks.push_back(bankJson(bank));
    readBank(banks.back());
  }
  if (json::stringify(banks).size() > 16 * 1024 * 1024) throw std::runtime_error("Banks too large");
  Object root{{"app",kAppName},{"version",3},{"schema_revision",1},{"app_version",WEAKKEY_VERSION},
              {"exported_at",exportedAt()},{"settings",preferences ? preferencesJson(*preferences) : Object{}}};
  root["sessions"] = std::move(records);
  root["word_banks"] = std::move(banks);
  if (!extras.extensionsJson.empty()) root["extensions"] = json::parse(extras.extensionsJson, {}, true);
  Object clocks;
  for (const auto& clock : extras.clockWatermarks) clocks[clock.scopeKey] = json::parse(clock.json, {}, true);
  if (!clocks.empty()) root["clockWatermarks"] = std::move(clocks);
  auto payload = json::stringify(root);
  if (payload.size() > kMaxFileBytes) throw std::runtime_error("Backup exceeds 64 MiB");
  // Validate the wire representation, including extension arrays and nested budgets.
  const auto checked=parseBackupJson(payload);
  if(!checked.ok() || checked.unknownTracksSkipped) throw std::runtime_error("Backup failed restore validation");
  return payload;
}

std::vector<std::pair<std::size_t, std::size_t>> BackupCodec::planVolumes(
    const std::vector<SessionRecord>& sessions, const std::optional<BackupPreferences>& preferences,
    const BackupExtras& extras, const VolumeLimits& limits) {
  const std::size_t base = exportBackupJson({}, preferences, extras).size();
  std::vector<std::pair<std::size_t, std::size_t>> volumes;
  std::size_t first = 0, events = 0, units = 0, bytes = base;
  for (std::size_t i = 0; i < sessions.size(); ++i) {
    const auto& s = sessions[i];
    const std::size_t e = s.events.size(), u = s.units.size() + s.probePlan.size();
    const std::size_t b = json::stringify(sessionJson(s)).size() + 1;
    if (i > first && (i - first >= limits.sessions || events + e > limits.events ||
                      units + u > limits.events || bytes + b > limits.bytes)) {
      volumes.emplace_back(first, i);
      first = i;
      events = units = 0;
      bytes = base;
    }
    events += e;
    units += u;
    bytes += b;
  }
  volumes.emplace_back(first, sessions.size());
  return volumes;
}

V2CompatExport BackupCodec::encodeV2CompatBackup(const std::vector<SessionRecord>& sessions) {
  V2CompatExport result;
  Array records;
  for (const auto& s : sessions) {
    if (v3::capabilities(s.track).isChinese) ++result.excludedZh;
    else if (s.track=="code" || s.track=="keys") ++result.excludedOther;
    else if (s.source == "sandbox") ++result.excludedSandbox;
    else if (s.mode == Mode::Custom || s.source == "temporary") ++result.excludedCustom;
    else if (s.schemeId != "none" || !oneOf(s.source, {"builtin","legacy"}) ||
             (!s.displayText.empty() && s.displayText != s.text) ||
             s.parts.size() != s.text.size() || s.parts.find_first_not_of("pte") != s.parts.npos)
      ++result.excludedOther;
    else {
      auto row = sessionJson(s, false);
      if (!readSession(row, false, false)) ++result.excludedOther;
      else records.push_back(std::move(row));
    }
  }
  result.included = static_cast<int>(records.size());
  result.excluded = static_cast<int>(sessions.size()) - result.included;
  Object root{{"app",kAppName},{"version",2},{"schema_revision",1},{"app_version",WEAKKEY_VERSION},
              {"exported_at",exportedAt()}};
  root["sessions"] = std::move(records);
  result.payload = json::stringify(root);
  return result;
}

V2CompatExport BackupCodec::previewV2CompatExport(const std::vector<SessionRecord>& sessions) {
  return encodeV2CompatBackup(sessions);
}

std::string BackupCodec::exportSummaryJson(
    const AppSettings& settings, const std::vector<SessionRecord>& sessions,
    const std::unordered_map<std::string, SessionSummary>& summaries,
    const AggregateStats& aggregate, const ImpactModel& impact) {
  Array rows;
  rows.reserve(sessions.size());
  for (const auto& session : sessions) {
    const auto summary = summaries.find(session.id);
    rows.push_back(sessionSummaryJson(session, summary == summaries.end() ?
                                     MetricsEngine::computeSummary(session) : summary->second));
  }

  Object categories;
  for (const auto& [category, baseline] : impact.categories) {
    categories.emplace(categoryToString(category), Object{
        {"expected_latency_ms", roundFixed(baseline.expectedLatMs, 1)},
        {"error_rate", roundFixed(baseline.errorRate, 4)}, {"weighted_n", roundFixed(baseline.weightedN, 1)}});
  }
  const auto letter = AdaptiveEngine::selectAutoFocus(Mode::Letter, sessions, impact);
  const auto bigram = AdaptiveEngine::selectAutoFocus(Mode::Bigram, sessions, impact);
  ExportOrder order(sessions);
  return json::stringify(Object{
      {"exported_at", exportedAt()}, {"app", kAppName}, {"settings", settingsToJson(settings)},
      {"type", "summary"}, {"sessions", std::move(rows)},
      {"overall", Object{{"letter_error_rate", roundFixed(aggregate.errRate, 4)},
                         {"in_word_latency_ms", roundFixed(aggregate.meanLat, 1)},
                         {"word_initial_latency_ms", roundFixed(aggregate.startLat, 1)},
                         {"first_try_letters", aggregate.firstTryLetters}}},
      {"error_kinds", kindCounts(aggregate.errorKinds)},
      {"letters", statList(std::move(order.letters), aggregate.letters, 1, impact.letters)},
      {"bigrams", statList(std::move(order.bigrams), aggregate.bigrams, 5, impact.bigrams)},
      {"impact_model", Object{{"half_life_sessions", kHalfLifeSessions}, {"smoothing_k", kSmoothingK},
                              {"error_cost_ms", roundFixed(impact.errCost, 0)}, {"categories", std::move(categories)}}},
      {"focus_status", Object{{"letter", focusStatusJson(Mode::Letter, sessions, impact)},
                              {"bigram", focusStatusJson(Mode::Bigram, sessions, impact)}}},
      {"confusions", confusionJson(std::move(order.confusions), aggregate)},
      {"auto_focus", Object{{"letter", Array(letter.begin(), letter.end())},
                            {"bigram", Array(bigram.begin(), bigram.end())}}}}, 2);
}

std::string BackupCodec::exportKeystrokesCsv(const std::vector<SessionRecord>& sessions) {
  std::string result = "session_id,session_mode,session_started_at,part,seq,pos,target,typed,correct,first_try,"
      "is_backspace,error_kind,word_initial,dt_ms,latency_ms,prev_char,word,ts_ms,pace_wpm";
  for (const auto& session : sessions) {
    const auto mode = modeToString(session.mode);
    const auto timestamp = isoDate(session.startedAtMs);
    const auto pace = csvNumber(session.pace);
    for (std::size_t i = 0; i < session.events.size(); ++i) {
      const auto& event = session.events[i];
      const char previous = charAt(session.text, event.pos - 1);
      const std::array<std::string, 19> fields{
          session.id, mode, timestamp, session.mode == Mode::Custom ? "custom" :
              charAt(session.parts, event.pos) == 't' ? "target" :
              charAt(session.parts, event.pos) == 'e' ? "exploration" : "probe",
          std::to_string(i), std::to_string(event.pos), KeyboardLayout::encodeChar(static_cast<char32_t>(event.target)),
          KeyboardLayout::encodeChar(event.typed), event.ok ? "1" : "0", event.firstTry ? "1" : "0",
          event.isBackspace ? "1" : "0", event.ok || event.isBackspace ? "" :
              errorKindToString(KeyboardLayout::classifyError(session.text, event.pos, event.typed, session.layout)),
          event.pos == 0 || previous == ' ' ? "1" : "0",
          hasDeltaTime(i, event) ? csvNumber(event.dtMs) : "", csvNumber(event.latMs),
          KeyboardLayout::encodeChar(static_cast<unsigned char>(previous)), KeyboardLayout::wordAt(session.text, event.pos),
          csvNumber(event.tsMs), pace};
      result += '\n';
      for (std::size_t j = 0; j < fields.size(); ++j) {
        if (j > 0) result += ',';
        appendCsvCell(result, fields[j]);
      }
    }
  }
  return result;
}

} // namespace weakkey::storage

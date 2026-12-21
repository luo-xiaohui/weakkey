#include "storage/backup_codec.hpp"

#include "core/adaptive_engine.hpp"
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

std::optional<KeystrokeEvent> readEvent(const Value& value, std::string_view text, bool legacy) {
  const auto pos = indexField(value, "p");
  const auto* target = textField(value, "t");
  const auto* key = textField(value, "k");
  const auto typed = key ? tryDecodeSingleUtf8(*key) : std::nullopt;
  const auto ts = numberField(value, "ts");
  const auto ok = eventFlag(value, "ok", legacy);
  const auto ft = eventFlag(value, "ft", legacy);
  const auto bs = eventFlag(value, "bs", legacy);
  if (!pos || static_cast<std::size_t>(*pos) >= text.size() || !target || target->size() != 1 ||
      target->front() != text[static_cast<std::size_t>(*pos)] || !typed || !ok || !ft || !bs ||
      !ts || *ts < 0 || *ts > std::numeric_limits<int>::max() - 0.5 ||
      !validOptionalNumber(value, "dt") || !validOptionalNumber(value, "lat")) return std::nullopt;
  const auto dt = numberField(value, "dt").value_or(0.0);
  const auto lat = numberField(value, "lat");
  if (dt < 0 || (lat && *lat < 0)) return std::nullopt;
  return KeystrokeEvent{*pos, target->front(), *typed, *ok, *ft, *bs, dt, lat, *ts};
}

std::optional<SessionRecord> readSession(const Value& value, bool legacy, bool custom) {
  const auto* id = textField(value, "id");
  const auto* text = textField(value, "text");
  const auto* parts = textField(value, "parts");
  const auto* events = value.find("events");
  const auto timestamp = numberField(value, "startedAt");
  const auto* raw = textField(value, "mode");
  const auto mode = raw ? tryParseMode(*raw) : std::nullopt;
  if (!mode || (*mode == Mode::Custom) != custom || !id || id->empty() || !text || text->empty() ||
      !parts || (!(legacy && parts->empty()) && parts->size() != text->size()) ||
      !events || !events->array() || !timestamp || *timestamp != std::trunc(*timestamp) ||
      (!legacy && *timestamp < 0) || std::abs(*timestamp) > kMaxDateMs ||
      !validOptionalNumber(value, "pace") || !validOptionalNumber(value, "paceKeep")) return std::nullopt;

  if ((custom && text->size() > kMaxCustomChars) ||
      !std::all_of(text->begin(), text->end(), [](char c) { return c >= ' ' && c <= '~'; }) ||
      parts->find_first_not_of(custom ? "c" : "pte") != std::string::npos) return std::nullopt;
  SessionRecord session;
  session.id = *id;
  session.mode = *mode;
  if (const auto* field = value.find("layout")) {
    const auto layout = field->string() ? tryParseLayout(*field->string()) : std::nullopt;
    if (!layout) return std::nullopt;
    session.layout = *layout;
  }
  session.startedAtMs = static_cast<std::int64_t>(*timestamp);
  session.text = *text;
  session.parts = parts->empty() ? std::string(text->size(), 'p') : *parts;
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
    auto event = readEvent(element, session.text, legacy);
    if (!event) return std::nullopt;
    if (event->ok && !event->isBackspace) ++correct;
    session.events.push_back(*event);
  }
  const auto pos = indexField(value, "pos");
  if (value.find("pos") && (!pos || (!legacy && static_cast<std::size_t>(*pos) > text->size()))) return std::nullopt;
  session.pos = std::min(pos.value_or(correct), static_cast<int>(text->size()));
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
  return p;
}

Value preferencesJson(const BackupPreferences& p) {
  Object obj, manual;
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
  return sequence != 0 || event.dtMs != 0.0;
}

Value sessionJson(const SessionRecord& session) {
  Array events;
  events.reserve(session.events.size());
  for (std::size_t i = 0; i < session.events.size(); ++i) {
    const auto& event = session.events[i];
    events.emplace_back(Object{
        {"p", event.pos}, {"t", std::string(1, event.target)}, {"k", utf8FromCodepoint(event.typed)},
        {"ok", static_cast<int>(event.ok)}, {"ft", static_cast<int>(event.firstTry)},
        {"bs", static_cast<int>(event.isBackspace)}, {"dt", hasDeltaTime(i, event) ? Value(event.dtMs) : Value{}},
        {"lat", optionalNumber(event.latMs)}, {"ts", event.tsMs}});
  }
  return Object{{"id", session.id}, {"mode", modeToString(session.mode)}, {"layout", layoutToString(session.layout)},
      {"startedAt", session.startedAtMs}, {"text", session.text}, {"parts", session.parts},
      {"focus", Array(session.focus.begin(), session.focus.end())}, {"cold", session.cold},
      {"manual", session.manual}, {"drill", session.drill}, {"pos", session.pos},
      {"events", std::move(events)}, {"pace", optionalNumber(session.pace)},
      {"paceKeep", optionalNumber(session.paceKeep)}};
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
      if (!trainingPolicy(s).contributesImpact) continue;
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
          settings.manualLetter, settings.manualBigram};
}

void BackupPreferences::applyTo(AppSettings& settings) const {
  if (targetAcc) settings.targetAcc = *targetAcc;
  if (sessionLen) settings.len = *sessionLen;
  if (paceOn) settings.paceOn = *paceOn;
  if (layout) settings.layout = *layout;
  if (statsRange) settings.statsRange = *statsRange;
  if (manualLetter) settings.manualLetter = *manualLetter;
  if (manualBigram) settings.manualBigram = *manualBigram;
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
  std::size_t sessionCount = 0, eventCount = 0;
  try {
    // Enforce limits while parsing, before allocating unbounded arrays.
    const auto root = json::parse(jsonText, [&](std::size_t depth, std::string_view name, std::size_t index) {
      if (depth == 0 || name == "sessions" || name == "custom_sessions") {
        if (++sessionCount > kMaxSessions) throw Code::TooManySessions;
      } else if (name == "events") {
        if (index >= kMaxEventsPerSession || ++eventCount > kMaxEvents) throw Code::TooManyEvents;
      } else if (index >= kMaxEvents) {
        throw Code::FileTooLarge;
      }
    });
    const auto* type = textField(root, "type");
    if ((type && *type == "summary") || root.find("overall") || root.find("impact_model") || root.find("field_docs"))
      return fail(Code::SummaryFile);

    const auto* version = root.find("version");
    if (!version && !root.array()) return fail(Code::InvalidEnvelope, "version");
    if (version && (!version->isNumber() || (version->number() != 1 && version->number() != 2)))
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
    const auto* custom = ext ? ext->find("custom_sessions") : nullptr;
    if (custom && !custom->array()) return fail(Code::InvalidEnvelope, "custom_sessions");
    if (const auto* prefs = ext ? ext->find("preferences") : nullptr) {
      result.preferences = readPreferences(*prefs);
      if (!result.preferences) return fail(Code::InvalidPreferences);
    }
    const auto read = [&](const Array& entries, bool isCustom) {
      for (const auto& entry : entries) {
        const auto* mode = textField(entry, "mode");
        const bool bareCustom = root.array() && mode && *mode == "custom";
        if (auto session = readSession(entry, legacy, isCustom || bareCustom)) {
          result.sessions.push_back(std::move(*session));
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
    if (result.sessions.empty()) result.errorCode = Code::NoValidSessions;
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

std::string BackupCodec::exportBackupJson(const std::vector<SessionRecord>& sessions,
                                          const std::optional<BackupPreferences>& preferences) {
  Array records, custom;
  for (const auto& session : sessions) {
    (session.mode == Mode::Custom ? custom : records).push_back(sessionJson(session));
  }
  Object extensions;
  extensions["custom_sessions"] = std::move(custom);
  if (preferences) extensions["preferences"] = preferencesJson(*preferences);
  Object root;
  root["app"] = kAppName;
  root["version"] = 2;
  root["schema_revision"] = 1;
  root["app_version"] = WEAKKEY_VERSION;
  root["exported_at"] = exportedAt();
  root["sessions"] = std::move(records);
  root["extensions"] = std::move(extensions);
  return json::stringify(root);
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
          std::to_string(i), std::to_string(event.pos), KeyboardLayout::encodeChar(static_cast<unsigned char>(event.target)),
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

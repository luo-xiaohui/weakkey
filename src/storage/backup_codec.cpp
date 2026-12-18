#include "storage/backup_codec.hpp"

#include "core/adaptive_engine.hpp"
#include "core/keyboard_layout.hpp"
#include "core/metrics_engine.hpp"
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
constexpr auto kAppName = "WeakKey Native 1.1";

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

bool flag(const Value& value, std::string_view key) {
  const auto* field = value.find(key);
  if (!field) return false;
  if (const auto* boolean = field->boolean()) return *boolean;
  return field->isNumber() && field->number() != 0.0;
}

std::optional<int> indexField(const Value& value, std::string_view key) {
  const auto index = numberField(value, key);
  if (!index || *index < 0 || *index > std::numeric_limits<int>::max() ||
      *index != std::trunc(*index)) return std::nullopt;
  return static_cast<int>(*index);
}

std::optional<char> nativeTypedKey(const std::string& key) {
  if (key.empty()) return std::nullopt;
  if (key.size() == 1) return key.front();
  // The JSON parser has already validated UTF-8. A second leading byte
  // would make this multiple Unicode code points instead of a single key.
  const auto isContinuation = [](unsigned char byte) { return (byte & 0xC0) == 0x80; };
  if (std::all_of(key.begin() + 1, key.end(), isContinuation)) return '?';
  return std::nullopt;
}

std::optional<KeystrokeEvent> readEvent(const Value& value, std::size_t textLength) {
  const auto pos = indexField(value, "p");
  const auto* target = textField(value, "t");
  const auto* key = textField(value, "k");
  const auto typed = key ? nativeTypedKey(*key) : std::nullopt;
  const auto ts = numberField(value, "ts");
  if (!pos || static_cast<std::size_t>(*pos) >= textLength || !target ||
      target->size() != 1 || !typed || !ts || *ts < 0.0 ||
      *ts > std::numeric_limits<int>::max() - 0.5) return std::nullopt;

  const auto dt = numberField(value, "dt").value_or(0.0);
  const auto lat = numberField(value, "lat");
  if (dt < 0.0 || (lat && *lat < 0.0)) return std::nullopt;
  return KeystrokeEvent{*pos, target->front(), *typed, flag(value, "ok"), flag(value, "ft"),
                        flag(value, "bs"), dt, lat, *ts};
}

std::optional<SessionRecord> readSession(const Value& value) {
  const auto* id = textField(value, "id");
  const auto* text = textField(value, "text");
  const auto* parts = textField(value, "parts");
  const auto* events = value.find("events");
  const auto timestamp = numberField(value, "startedAt");
  if (!id || id->empty() || !text || !parts || (!parts->empty() && parts->size() != text->size()) ||
      text->size() > static_cast<std::size_t>(std::numeric_limits<int>::max()) ||
      !events || !events->array() || !timestamp ||
      std::abs(*timestamp) > kMaxDateMs) return std::nullopt;

  SessionRecord session;
  session.id = *id;
  if (const auto* mode = textField(value, "mode")) session.mode = modeFromString(*mode);
  session.startedAtMs = static_cast<std::int64_t>(*timestamp);
  session.text = *text;
  session.parts = *parts;
  if (const auto* focus = value.find("focus"); focus && focus->array()) {
    for (const auto& element : *focus->array()) {
      if (const auto* key = element.string()) session.focus.push_back(*key);
    }
  }
  session.cold = flag(value, "cold");
  session.manual = flag(value, "manual");
  session.drill = flag(value, "drill");
  session.pace = numberField(value, "pace");
  if (session.pace && (*session.pace <= 0.0 || *session.pace > 1000.0)) session.pace.reset();
  session.paceKeep = numberField(value, "paceKeep");
  if (session.paceKeep) session.paceKeep = std::clamp(*session.paceKeep, 0.0, 1.0);
  session.events.reserve(events->array()->size());
  int correct = 0;
  for (const auto& element : *events->array()) {
    auto event = readEvent(element, session.text.size());
    if (!event) return std::nullopt;
    if (event->ok && !event->isBackspace && correct < static_cast<int>(text->size())) ++correct;
    session.events.push_back(*event);
  }
  session.pos = std::min(indexField(value, "pos").value_or(correct), static_cast<int>(text->size()));
  return session;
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
        {"p", event.pos}, {"t", std::string(1, event.target)}, {"k", std::string(1, event.typed)},
        {"ok", static_cast<int>(event.ok)}, {"ft", static_cast<int>(event.firstTry)},
        {"bs", static_cast<int>(event.isBackspace)}, {"dt", hasDeltaTime(i, event) ? Value(event.dtMs) : Value{}},
        {"lat", optionalNumber(event.latMs)}, {"ts", event.tsMs}});
  }
  return Object{{"id", session.id}, {"mode", modeToString(session.mode)},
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
      {"id", session.id}, {"mode", modeToString(session.mode)}, {"started_at", isoDate(session.startedAtMs)},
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
  return {score, std::move(item)};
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
  std::unordered_set<Key> seen_;
  std::vector<Key> order_;
};

struct ExportOrder {
  KeyOrder<char> letters;
  KeyOrder<std::string> bigrams;
  KeyOrder<std::string> confusions;

  explicit ExportOrder(const std::vector<SessionRecord>& sessions) {
    for (const auto& s : sessions) {
      for (const auto& e : s.events) {
        if (e.isBackspace) continue;
        if (!e.ok) confusions.add({e.target, '>', e.typed});
        if (!e.firstTry) continue;
        letters.add(e.target);
        const char prev = charAt(s.text, e.pos - 1);
        if (MetricsEngine::isInWordTransition(prev, e.target)) bigrams.add({prev, e.target});
        const char next = charAt(s.text, e.pos + 1);
        if (!e.ok && isLowerLetter(e.target) && isLowerLetter(next) &&
            KeyboardLayout::classifyError(s.text, e.pos, e.typed) == ErrorKind::Ahead) {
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
    if constexpr (std::is_same_v<Key, char>) rows.push_back(statRow(KeyboardLayout::encodeChar(key), sample->second, item));
    else rows.push_back(statRow(key, sample->second, item));
  }
  std::stable_sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.impact > b.impact; });
  Array result;
  result.reserve(rows.size());
  for (auto& row : rows) result.push_back(std::move(row.json));
  return result;
}

Value confusionJson(KeyOrder<std::string> order, const AggregateStats& aggregate) {
  for (const auto& [key, count] : aggregate.confusions) order.add(key);
  auto keys = order.keys();
  std::erase_if(keys, [&](const auto& key) { return key.size() != 3 || !aggregate.confusions.contains(key); });
  std::stable_sort(keys.begin(), keys.end(), [&](const auto& a, const auto& b) {
    return aggregate.confusions.at(a) > aggregate.confusions.at(b);
  });
  Array result;
  for (const auto& key : keys) {
    const auto meta = aggregate.confMeta.find(key);
    const auto relation = KeyboardLayout::relationDescription(key[0], key[2],
        meta == aggregate.confMeta.end() ? std::nullopt : std::optional<ConfusionMeta>(meta->second));
    result.emplace_back(Object{{"target", KeyboardLayout::encodeChar(key[0])},
        {"typed", KeyboardLayout::encodeChar(key[2])}, {"count", aggregate.confusions.at(key)},
        {"relation", relation}});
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

const Value& fieldDocs() {
  static const auto value = json::parse(R"json(
    {
      "keystrokes.csv": {
        "session_id": "练习组 ID",
        "session_mode": "letter=字母练习，bigram=组合练习，test=标准测试",
        "part": "target=针对弱点的词，probe=随机常用词（诊断用）",
        "seq": "本组内第几次击键（含回删）",
        "pos": "目标文本中的字符位置",
        "target": "应打字符（space=空格）",
        "typed": "实际按键（backspace=回删）",
        "correct": "1=打对",
        "first_try": "1=该位置的第一次击键（出错率按它算）",
        "is_backspace": "1=回删键（打错会停住，回删不起作用，只记录习惯）",
        "error_kind": "打错时的类型：ahead=抢打下一个字母，repeat=重复上一个，samefinger=同一手指按错排，adjacent=按到旁边的键，samehand=同手错指，crosshand=左右手混淆，other=其他",
        "word_initial": "1=词首字符",
        "dt_ms": "距上一次任何击键的毫秒数",
        "latency_ms": "打对时，距上一个打对的键的毫秒数（>2000 视为停顿不计）",
        "prev_char": "目标文本中的前一个字符",
        "word": "所在单词",
        "ts_ms": "距本组第一次击键的毫秒数",
        "pace_wpm": "这组的领跑速度（WPM，空=没开领跑）"
      },
      "rules": "打错停住、打对才前进；练习模式 WPM=打对字符数/5/有效分钟（停顿>2s 按 2s 计），标准测试 60s WPM=打对字符数/5/实际总分钟（至少 1 分钟）；准确率按四舍五入到 0.1% 与目标比较；字母 mean_latency_ms 只算词内，词首单独为 word_initial_latency_ms；抢打（ahead 且下一字符为字母）记在被颠倒的那对字母上且同一发生不双倍计错；sessions.rhythmIqr=按组合类型归一化后的词内四分位波动，hesitations=词内卡顿次数（>max(450ms, 2×中位数)），cv=词内用时的标准差除以均值；sessions.drill=错慢词短练（不计入领跑与轮换基线）；领跑分模式独立记忆，起步=近 5 组整组 WPM 中位数×1.03，范围为基准的 92% 至 118%（最低 15 WPM），达标回速直接回弹至基准"
    }
  )json");
  return value;
}

void appendCsvCell(std::string& out, std::string_view cell) {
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

ImportResult BackupCodec::parseBackupJson(const std::string& jsonText) {
  ImportResult result;
  try {
    const auto root = json::parse(jsonText);
    const auto* wrapped = root.find("sessions");
    const auto* records = wrapped ? wrapped->array() : root.array();
    if (records) {
      for (const auto& entry : *records) {
        if (auto session = readSession(entry)) result.sessions.push_back(std::move(*session));
        else ++result.invalidSkipped;
      }
    }
    std::stable_sort(result.sessions.begin(), result.sessions.end(), [](const auto& a, const auto& b) {
      return a.startedAtMs < b.startedAtMs;
    });
    result.totalParsed = static_cast<int>(result.sessions.size());
    if (result.sessions.empty()) result.errorMessage = "文件里没有可导入的练习记录（需要「完整备份」文件，不是 summary.json）。";
  } catch (const std::runtime_error& error) {
    result.errorMessage = "读取失败：" + std::string(error.what());
  }
  return result;
}

std::string BackupCodec::exportBackupJson(const std::vector<SessionRecord>& sessions) {
  Array records;
  records.reserve(sessions.size());
  for (const auto& session : sessions) records.push_back(sessionJson(session));
  return json::stringify(Object{{"app", kAppName}, {"version", 2},
                               {"exported_at", exportedAt()}, {"sessions", std::move(records)}});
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
      {"field_docs", fieldDocs()}, {"sessions", std::move(rows)},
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
          session.id, mode, timestamp, charAt(session.parts, event.pos) == 't' ? "target" : "probe",
          std::to_string(i), std::to_string(event.pos), KeyboardLayout::encodeChar(event.target),
          KeyboardLayout::encodeChar(event.typed), event.ok ? "1" : "0", event.firstTry ? "1" : "0",
          event.isBackspace ? "1" : "0", event.ok || event.isBackspace ? "" :
              errorKindToString(KeyboardLayout::classifyError(session.text, event.pos, event.typed)),
          event.pos == 0 || previous == ' ' ? "1" : "0",
          hasDeltaTime(i, event) ? csvNumber(event.dtMs) : "", csvNumber(event.latMs),
          KeyboardLayout::encodeChar(previous), KeyboardLayout::wordAt(session.text, event.pos),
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

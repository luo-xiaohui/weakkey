#include "core/adaptive_engine.hpp"
#include "core/keyboard_layout.hpp"
#include "core/metrics_engine.hpp"
#include "core/session_generator.hpp"
#include "core/typing_controller.hpp"
#include "core/word_bank.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <optional>
#include <random>
#include <source_location>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

using namespace weakkey::core;

namespace {

using namespace std::chrono_literals;

void check(bool passed, std::string_view description,
           const std::source_location& at = std::source_location::current()) {
  if (!passed) throw std::runtime_error(std::to_string(at.line()) + ": " + std::string(description));
}

bool near(double actual, double expected, double tolerance = 1e-10) {
  return std::abs(actual - expected) <= tolerance;
}

SessionRecord sample(std::string text, Mode mode = Mode::Letter) {
  SessionRecord record;
  record.mode = mode;
  record.text = std::move(text);
  record.parts.assign(record.text.size(), 'p');
  return record;
}

void addEvent(SessionRecord& session, int pos, char typed, bool first, double ts,
              std::optional<double> latency = std::nullopt) {
  const char target = session.text.at(static_cast<std::size_t>(pos));
  const bool backspace = typed == '\b';
  const bool correct = typed == target;
  const double previous = session.events.empty() ? 0.0 : session.events.back().tsMs;
  session.events.push_back({pos, target, static_cast<unsigned char>(typed), correct, first, backspace, ts - previous, latency, ts});
  if (correct) session.pos = pos + 1;
}

std::vector<std::string> wordsOf(const std::string& text) {
  std::istringstream in(text);
  std::vector<std::string> result;
  for (std::string word; in >> word;) result.push_back(word);
  return result;
}

void testKeyboardAndBank() {
  check(modeToString(Mode::Letter) == "letter" && tryParseMode("practice") == Mode::Bigram &&
        tryParseMode("test") == Mode::Test && !tryParseMode("unknown"), "strict mode names");
  check(categoryToString(BigramCategory::Alternate) == "alt" &&
        errorKindToString(ErrorKind::Repeat) == "repeat", "category and error tokens");
  check(KeyboardLayout::finger('\\') == Finger::RightPinky && !KeyboardLayout::hand(' ') &&
        KeyboardLayout::hand('?') == Hand::Right, "finger and hand assignments");
  check(KeyboardLayout::areAdjacent('a', 'w') && KeyboardLayout::areAdjacent(';', '/') &&
        !KeyboardLayout::areAdjacent('a', 'e') && KeyboardLayout::areAdjacent('q', '1'), "NB grid");
  check(KeyboardLayout::bigramCategory('l', 'l') == BigramCategory::SameKey &&
        KeyboardLayout::bigramCategory('e', 'd') == BigramCategory::SameFinger &&
        KeyboardLayout::bigramCategory('s', 't') == BigramCategory::SameHand &&
        KeyboardLayout::bigramCategory('t', 'h') == BigramCategory::Alternate, "motor categories");
  check(KeyboardLayout::classifyError("aba", 1, 'a') == ErrorKind::Ahead &&
        KeyboardLayout::classifyError("abz", 1, 'a') == ErrorKind::Repeat &&
        KeyboardLayout::classifyError("ok", 0, 'l') == ErrorKind::SameFinger &&
        KeyboardLayout::classifyError("ok", 0, 'i') == ErrorKind::Adjacent &&
        KeyboardLayout::classifyError("ok", 0, 'm') == ErrorKind::SameHand &&
        KeyboardLayout::classifyError("ok", 0, 'a') == ErrorKind::CrossHand &&
        KeyboardLayout::classifyError("ok", 0, U'🚀') == ErrorKind::Other, "error priority");
  check(KeyboardLayout::encodeChar(' ') == "space" && KeyboardLayout::encodeChar('\b') == "backspace" &&
        KeyboardLayout::wordAt("just one", 4) == "just" &&
        KeyboardLayout::relation('t', 'h') == KeyRelation::CrossHand,
        "reference display helpers");
  const auto& rows = KeyboardLayout::ansiRows(KeyboardPlatform::MacOS);
  const auto& windows = KeyboardLayout::ansiRows(KeyboardPlatform::Windows);
  check(windows[0].back().label == "Backspace" && windows[2].front().label == "Caps" &&
        windows[2].back().label == "Enter" && windows[4].size() == 7 && windows[4][3].code == ' ' &&
        windows[4][1].label == "Win" && rows[2].back().label == "return", "platform-specific ANSI keycaps");
#ifdef _WIN32
  check(&KeyboardLayout::ansiRows() == &windows, "default Windows keycaps");
#else
  check(&KeyboardLayout::ansiRows() == &rows, "default Mac keycaps");
#endif
  check(rows.size() == 5 && rows[0].size() == 14 && rows[1].size() == 14 &&
        rows[2].size() == 13 && rows[3].size() == 12 && rows[4].size() == 10 &&
        rows[2][1].homeRow && !rows[2][5].homeRow && rows[4][4].widthWeight == 5.2 &&
        rows[4][4].printable && !rows[4][8].printable, "ANSI rows and widths");

  const auto& bank = WordBank::instance();
  const auto& words = bank.words();
  check(words.size() >= 1055 && std::unordered_set(words.begin(), words.end()).size() == words.size(),
        "unique word count");
  std::uint64_t wordHash = 14695981039346656037ULL;
  const auto stepHash = [](std::uint64_t& hash, unsigned value) { hash = (hash ^ value) * 1099511628211ULL; };
  for (std::size_t i = 0; i < words.size(); ++i) {
    if (i != 0 && i < 360) stepHash(wordHash, ' ');
    const auto& word = words[i];
    for (std::size_t j = 0; j < word.size(); ++j) {
      check(isLowerLetter(word[j]), "lowercase dictionary");
      if (i < 360) stepHash(wordHash, static_cast<unsigned char>(word[j]));
      const auto& letters = bank.wordsForLetter(word[j]);
      check(std::count(letters.begin(), letters.end(), static_cast<int>(i)) == 1, "letter index");
      if (j > 0) {
        const auto& bigrams = bank.wordsForBigram(word.substr(j - 1, 2));
        check(std::count(bigrams.begin(), bigrams.end(), static_cast<int>(i)) == 1, "bigram index");
      }
    }
  }
  std::uint64_t frequencyHash = 14695981039346656037ULL;
  int nonDefault = 0;
  for (char a = 'a'; a <= 'z'; ++a) {
    for (char b = 'a'; b <= 'z'; ++b) {
      const double frequency = bank.bigramFrequency({a, b});
      if (frequency != 0.05) ++nonDefault;
      stepHash(frequencyHash, static_cast<unsigned>(std::round(frequency * 100)));
    }
  }
  check(wordHash == 0x780d7c3709bbaac7ULL && frequencyHash == 0x86adcea56ccc65ULL && nonDefault == 400,
        "first 360 words and all 400 bigram values");
  check(near(bank.wordFreqWeight(0), 1.0 / std::sqrt(15.0)) &&
        bank.wordsForLetter(' ').empty() && bank.wordsForBigram(" x").empty(), "word weights and empty indexes");
}

void testAggregateAndImpact() {
  auto swap = sample("ante");
  addEvent(swap, 0, 'a', true, 0);
  addEvent(swap, 1, 't', true, 90);
  addEvent(swap, 1, 'n', false, 140, 140);
  addEvent(swap, 2, 'n', true, 200);
  addEvent(swap, 2, 't', false, 250, 110);
  addEvent(swap, 3, 'e', true, 350, 100);
  auto truncated = swap;
  truncated.events.resize(2);
  truncated.pos = 1;
  const auto all = MetricsEngine::aggregate({swap, truncated});
  check(all.bigrams.at("an").n == 2 && all.bigrams.at("an").err == 0 &&
        all.bigrams.at("nt").n == 2 && all.bigrams.at("nt").err == 2, "one swap charge per occurrence");
  check(all.errorKinds.at(ErrorKind::Ahead) == 2 && all.errorKinds.at(ErrorKind::Repeat) == 1 &&
        all.confMeta.at({'n', 't'}).ahead == 2, "first-try types and confusion metadata");
  check(near(all.errRate, 0.5) && near(all.meanLat, 100), "first-try letter rate and latency");
  const auto detail = MetricsEngine::buildItemDetail({swap, truncated}, false, "nt");
  check(detail.confusions.size() == 1 && detail.confusions.front().expected == 'n' &&
        detail.confusions.front().typed == 't' && detail.confusions.front().kind == ErrorKind::Ahead &&
        detail.confusions.front().count == 2 && detail.topConfusions.size() == 1 &&
        detail.topConfusions.front() == std::pair(ConfusionKey{'n', 't'}, 2) &&
        MetricsEngine::buildItemDetail({swap}, false, "an").confusions.empty(), "swap charged to one pair only");
  const auto single = MetricsEngine::buildItemDetail({swap}, true, "t");
  check(single.topConfusions.front().first.typed == 'n' && single.confusions.front().kind == ErrorKind::Repeat,
        "letter detail preserves its typed-only display");

  auto mistakes = sample("aaaaaaaa");
  for (const char typed : std::string_view("bcdefghh")) {
    const int pos = mistakes.pos;
    addEvent(mistakes, pos, typed, true, 200 * pos);
    addEvent(mistakes, pos, 'a', false, 200 * pos + 100);
  }
  const auto ranked = MetricsEngine::buildItemDetail({mistakes}, true, "a");
  check(ranked.confusions.size() == 6 && ranked.confusions.front().typed == 'h' &&
        ranked.confusions.front().count == 2 && ranked.confusions.back().typed == 'f',
        "detail keeps the six most frequent confusions in stable order");

  const auto impact = MetricsEngine::computeImpact({swap, truncated});
  const auto& nt = impact.bigrams.at("nt");
  const double oldWeight = std::pow(0.5, 1.0 / 8.0);
  check(near(nt.n, 1.0 + oldWeight) && near(nt.err, nt.n) && nt.latN == 0, "weighted swap and truncation");
  check(near(impact.meanIn, 190) && near(impact.medIn, 190) && near(impact.errCost, 450),
        "clean latency and small-sample correction cost");
  check(near(nt.errS, (nt.err + kErrSmoothingK * nt.catErr) / (nt.n + kErrSmoothingK)) &&
        near(nt.impact, nt.freq * (nt.exLat + nt.exErr)), "impact smoothing and weighting");

  auto initial = sample("no");
  addEvent(initial, 0, 'o', true, 0);
  const auto first = MetricsEngine::aggregate({initial});
  check(first.bigrams.at("no").n == 1 && first.bigrams.at("no").errRate() == 1.0,
        "word-initial swap receives a sample");
  const auto charged = MetricsEngine::computeImpact({initial}).bigrams.at("no");
  check(charged.n == first.bigrams.at("no").n && charged.err == first.bigrams.at("no").err,
        "initial swap agrees with aggregate");

  check(MetricsEngine::quantileSorted({1, 3, 5, 9}, 0.75) == 6.0 &&
        MetricsEngine::quantileSorted({}, 0.5) == 0.0 &&
        MetricsEngine::weightedMedian({{300, 1}, {100, 2}, {200, 1}}) == 100.0 &&
        !MetricsEngine::weightedMedian({}), "quantile and weighted median");

  auto repeat = sample("ante ante");
  repeat.id = "repeat";
  addEvent(repeat, 1, 't', true, 100);
  addEvent(repeat, 2, 't', true, 200, 100);
  addEvent(repeat, 7, 't', true, 900, 400);
  const auto letter = MetricsEngine::buildItemDetail({repeat}, true, "t");
  const auto bigram = MetricsEngine::buildItemDetail({repeat}, false, "nt");
  check(letter.history.size() == 1 && letter.history[0].sessionId == "repeat" &&
        letter.topSlowBigrams.front().first == "nt", "letter history and incoming bigrams");
  check(bigram.history.size() == 1 && bigram.history[0].err == 1 &&
        bigram.topConfusions.front() == std::pair(ConfusionKey{'n', 't'}, 1) &&
        bigram.topSlowWords.front().word == "ante" && near(bigram.topSlowWords.front().meanLatMs, 250),
        "bigram history, swap confusions, and associated words");
  repeat.text += " ante";
  addEvent(repeat, 11, 't', true, 1000);
  const auto truncatedDetail = MetricsEngine::buildItemDetail({repeat}, false, "nt");
  const auto expected = MetricsEngine::aggregate({repeat}).bigrams.at("nt");
  check(truncatedDetail.history.size() == 1 && expected.n == 3 && expected.err == 2 &&
        truncatedDetail.history.front().n == expected.n && truncatedDetail.history.front().err == expected.err &&
        truncatedDetail.history.front().meanLatMs == expected.meanLat(),
        "target-only history keeps the swap sample when the next position is unfinished");
}

void testSummaries() {
  check(accTenths(0.9597) >= 960 && isAccOk(0.9597, 96) && !isAccOk(0.9594, 96),
        "accuracy rounds to a tenth of a percent");
  auto test = sample(std::string(21, 'a'), Mode::Test);
  for (int pos = 0; pos < 21; ++pos) {
    const auto lat = pos > 0 ? std::optional<double>(3000.0) : std::nullopt;
    addEvent(test, pos, 'a', true, pos * 2900.0, lat);
  }
  addEvent(test, 20, '\b', false, 59999.2);
  const auto summary = MetricsEngine::computeSummary(test);
  check(summary.chars == 21 && summary.ok == 21 && summary.durationMs == 60000 &&
        near(summary.wpm, 4.2) && near(summary.activeWpm, 6.0) && summary.probeWpm == summary.wpm &&
        summary.probeAcc == 1.0 && summary.probeChars == 20 && summary.backspaces == 1,
        "test WPM uses net characters over at least 60 seconds");
  test.events.back().tsMs = 60000.6;
  check(MetricsEngine::computeSummary(test).durationMs == 60001, "late standard test event sets duration");
  test.mode = Mode::Letter;
  check(near(MetricsEngine::computeSummary(test).wpm, 6.0), "practice caps every correct-key interval");

  auto zeroTime = sample(std::string(21, 'a'));
  for (int pos = 0; pos < 21; ++pos) addEvent(zeroTime, pos, 'a', true, 0.0, 0.0);
  const auto zeroSummary = MetricsEngine::computeSummary(zeroTime);
  check(zeroSummary.wpm == 0.0 && zeroSummary.activeWpm == 0.0 && zeroSummary.probeWpm == 0.0,
        "zero-millisecond latencies yield finite practice and probe WPM");
  zeroTime.events[1].latMs = std::numeric_limits<double>::denorm_min();
  check(MetricsEngine::computeSummary(zeroTime).activeWpm == 0.0,
        "an imported subnormal latency also produces finite WPM");

  auto rhythm = sample("aaaaaaa slow fast");
  addEvent(rhythm, 0, 'a', true, 0);
  const double lats[] = {100, 150, 200, 250, 300, 600};
  double ts = 0.0;
  for (int i = 0; i < 6; ++i) {
    ts += lats[i];
    addEvent(rhythm, i + 1, 'a', true, ts, lats[i]);
  }
  const auto r = MetricsEngine::computeSummary(rhythm);
  check(MetricsEngine::isInWordTransition("ab", 1) && !MetricsEngine::isInWordTransition("ab", 2) &&
        MetricsEngine::isInWordTransition('a', 'b') && !MetricsEngine::isInWordTransition('a', ' ') &&
        !MetricsEngine::isInWordTransition(' ', 'b') && MetricsEngine::computeHesitationThreshold(100) == 450 &&
        MetricsEngine::computeHesitationThreshold(300) == 600, "shared transition and hesitation rules");
  check(near(r.medIn, 225) && near(r.rhythmIqr, 125.0 / 225) && r.hesitations == 1 &&
        r.cv > 0.0 && near(r.meanLat, 1600.0 / 6), "rhythm IQR, hesitation threshold and CV");
  addEvent(rhythm, 8, 'w', true, 2000);
  addEvent(rhythm, 9, '\b', false, 2100);
  addEvent(rhythm, 10, 'p', true, 2200);
  check(MetricsEngine::extractDrillWords(rhythm, r) == std::vector<std::string>{"aaaaaaa", "slow"},
        "ordered, deduplicated slow and incorrect drill words");
}

void testKeyboardParity() {
  // Same 95 x 95 printable ASCII matrices and enum order as web/tests/parity.test.mjs.
  constexpr std::uint64_t matrices[] = {0xd6e536acb3a1b3e0ULL, 0xb27fc2d2edbb1350ULL,
                                        0x68e1829e8af8e158ULL, 0x89df1d58a8c0e324ULL};
  for (const auto layout : {KeyboardLayoutId::QwertyUs, KeyboardLayoutId::Colemak,
                            KeyboardLayoutId::ColemakDh, KeyboardLayoutId::Dvorak}) {
    std::uint64_t hash = 14695981039346656037ULL;
    const auto add = [&](auto v) { hash = (hash ^ static_cast<unsigned>(v)) * 1099511628211ULL; };
    for (char a = ' '; a <= '~'; ++a) {
      for (char b = ' '; b <= '~'; ++b) {
        const auto x = static_cast<unsigned char>(a), y = static_cast<unsigned char>(b);
        add(KeyboardLayout::areAdjacent(x, y, layout));
        add(KeyboardLayout::relation(x, y, layout));
        add(KeyboardLayout::classifyError(std::string(1, a), 0, y, layout));
      }
    }
    check(hash == matrices[static_cast<std::size_t>(layout)], "all directed ANSI pairs");
  }
}

void addPair(SessionRecord& record, std::string_view key, double latency, int n = 1) {
  for (int i = 0; i < n; ++i) {
    const int pos = static_cast<int>(record.text.size()) + 1;
    record.text += key;
    record.text += ' ';
    record.parts += "ppp";
    addEvent(record, pos, key[1], true, pos * 200.0, latency);
  }
}

void testConfidence() {
  auto record = sample("the");
  addEvent(record, 0, 'h', true, 0);
  addEvent(record, 0, 't', false, 100);
  addEvent(record, 1, 'h', true, 900, 800);
  addEvent(record, 2, 'e', true, 1050, 150);
  const auto m = MetricsEngine::computeImpact({record});
  const auto& th = m.bigrams.at("th");
  check(th.err == 1 && th.n == 1 && th.latN == 0 && th.latSum == 0 && th.latW2 == 0 &&
        th.latSqSum == 0 && m.medIn == 150 && m.meanIn == 150, "post-error latency excluded");
  auto recovery = sample("");
  addPair(recovery, "an", 200, 20);
  for (const int lat : {450, 500, 550, 600, 9000}) {
    recovery.text += "th ";
    recovery.parts += "ppp";
    const int pos = static_cast<int>(recovery.text.size()) - 2;
    addEvent(recovery, pos, 'x', true, pos * 100.0);
    addEvent(recovery, pos, 'h', false, pos * 100.0 + lat, lat);
  }
  check(MetricsEngine::computeImpact({recovery}).errCost == 350, "median recovery rejects outlier");
  auto mix = sample("");
  addPair(mix, "an", 200, 60);
  addPair(mix, "th", 300, 10);
  addPair(mix, "ah", 80, 10);
  const auto letter = MetricsEngine::computeImpact({mix}).letters.at('h');
  check(letter.resSum == -200 && letter.resSqSum == 244000 && letter.exLatSigned < 0 &&
        letter.exLat == 0 && letter.impact == 0 && letter.nEff == 20, "signed incoming residuals cancel");
}

void testGraduationAndSlots() {
  auto baseline = sample("", Mode::Bigram);
  baseline.id = "before";
  addPair(baseline, "an", 180, 60);
  addPair(baseline, "th", 400, 16);
  std::vector<SessionRecord> sessions{baseline};
  HistoryCache cache;
  for (int i = 0; i < 26; ++i) {
    auto other = sample("", Mode::Bigram);
    other.id = std::to_string(i);
    if (i == 0) other.focus = {"th"};
    addPair(other, "an", 180, 10);
    sessions.push_back(other);
    cache.sync(sessions);
    const auto model = cache.impact();
    const auto status = AdaptiveEngine::computeFocusStatus(Mode::Bigram, sessions, model, &cache).at("th");
    check(status.status != FocusState::Done && cache.freshAttempts(1, "th") == 0, "decay alone never graduates");
    if (i == 25) {
      check(status.startImpact && status.impact <= 0.4 * *status.startImpact &&
            model.bigrams.at("th").n < 4 && status.status == FocusState::Past, "26-round stale th regression");
    }
  }
  check(cache.prefixCount() == 1 && cache.impact() == MetricsEngine::computeImpact(sessions), "prefix reuse");
  sessions.resize(2);
  auto improved = MetricsEngine::computeImpact(sessions);
  improved.bigrams.at("th").impact = improved.bigrams.at("th").excess = 0;
  auto fresh = sample("", Mode::Test);
  addPair(fresh, "th", 180, 5);
  sessions.push_back(fresh);
  const auto state = [&] {
    return AdaptiveEngine::computeFocusStatus(Mode::Bigram, sessions, improved).at("th").status;
  };
  check(state() != FocusState::Done, "five fresh attempts insufficient");
  addPair(sessions.back(), "th", 180);
  check(state() == FocusState::Done, "six attempts across adaptive modes");
  improved.bigrams.at("th").nEff = 3.9;
  check(state() != FocusState::Done, "insufficient Kish effective sample");

  ImpactModel slots;
  double score = 1000;
  for (const auto key : {"th", "he", "in", "an", "er", "on"}) {
    auto& x = slots.bigrams[key];
    x.n = x.nEff = 10;
    x.excess = x.excessLow = 30;
    x.impactLow = score--;
  }
  const auto pick = [&] { return AdaptiveEngine::selectAutoFocus(Mode::Bigram, {}, slots); };
  check(pick() == std::vector<std::string>{"th", "he", "in", "an"}, "normal top four");
  slots.bigrams["er"].exLatSigned = 300;
  slots.bigrams["on"].errS = 0.2;
  slots.bigrams["on"].excessLow = 40;
  const auto focus = pick();
  check(focus.back() == "on" && AdaptiveEngine::explainFocus(Mode::Bigram, focus, false, {}, slots)
        .at("on").bottleneck, "strongest remaining bottleneck replaces last slot");
  auto source = sample("on", Mode::Bigram);
  source.focus = focus;
  std::mt19937 rng(7);
  const auto drill = DrillSessionGenerator(source, {}, Mode::Bigram).generate({{}, {}, {}, slots, rng});
  check(!drill.why.at("on").bottleneck, "drill does not inherit automatic bottleneck badge");
  slots.bigrams["on"].nEff = 3;
  slots.bigrams["er"].excessLow = 1.5;
  check(pick().back() == "an", "bottlenecks must qualify");
}

// The English model and the pacer know one keyboard layout.
void testLayouts() {
  std::vector<SessionRecord> history;
  std::unordered_map<std::string, SessionSummary> summaries;
  for (int i = 0; i < 6; ++i) {
    auto s = sample("", Mode::Letter);
    s.id = "r" + std::to_string(i);
    s.pace = 48;
    addPair(s, "an", 180, 20);
    history.push_back(s);
    summaries[s.id].wpm = 48;
    summaries[s.id].acc = .963;
  }
  HistoryCache cache(KeyboardLayoutId::Dvorak);
  cache.sync(history);
  check(cache.impact().letters.empty() && cache.summaries().size() == 6, "another layout has its own model");
  cache.setLayout(KeyboardLayoutId::QwertyUs);
  cache.sync(history);
  check(cache.impact() == MetricsEngine::computeImpact(history), "the layout that was typed");
  check(MetricsEngine::computeImpact(history, KeyboardLayoutId::Dvorak).letters.empty(), "one layout without a cache");
  AppSettings settings;
  settings.targetAcc = 96;
  const auto pace = [&](std::size_t n) {
    return AdaptiveEngine::computeAutoPace(Mode::Letter, settings, {history.end() - static_cast<std::ptrdiff_t>(n), history.end()}, summaries);
  };
  check(pace(3) == 48 && pace(4) == 49, "meeting the target takes four rounds for one step");
  for (auto& [id, x] : summaries) x.wpm = 47.5;
  check(pace(4) == 48, "falling behind the pacer is not keeping up");
  settings.layout = KeyboardLayoutId::Dvorak;
  std::mt19937 rng(3);
  HistoryCache dvorak(KeyboardLayoutId::Dvorak);
  check(pace(4) == AdaptiveEngine::computeAutoPace(Mode::Letter, settings, {}, {}), "a new layout starts its own pace");
  check(createSessionGenerator(Mode::Letter)->generate({settings, history, {}, {}, rng, &dvorak}).cold,
        "a new layout is calibrated first");
}

void testEvidenceAndCache() {
  auto before = sample("", Mode::Bigram);
  before.id = "before";
  addPair(before, "an", 180, 60);
  addPair(before, "th", 200, 8);
  auto focus = sample("", Mode::Bigram);
  focus.id = "focus";
  focus.focus = {"th"};
  addPair(focus, "th", 180);
  auto drill = sample("", Mode::Bigram);
  drill.id = "drill";
  drill.drill = true;
  for (int i = 0; i < 20; ++i) {
    drill.text += "the ";
    drill.parts += "tttt";
    addEvent(drill, i * 4 + 1, 'h', true, 300 * i, 150);
    addEvent(drill, i * 4 + 2, 'e', true, 300 * i + 150, 150);
  }
  std::vector<SessionRecord> history{before, focus, drill};
  HistoryCache cache;
  const auto state = [&] {
    cache.sync(history);
    return AdaptiveEngine::computeFocusStatus(Mode::Bigram, history, cache.impact(), &cache).at("th");
  };
  auto status = state();
  check(status.startExcess && *status.startExcess > 8 && *status.startExcess < 10 &&
        status.excess <= 8 && status.status != FocusState::Done &&
        cache.freshAttempts(1, "th") == 1 && cache.freshAttempts(1, "h") == 1,
        "20 fast drill repetitions cannot graduate th");
  auto normal = sample("", Mode::Letter);
  normal.id = "regular";
  addPair(normal, "th", 180, 4);
  history.push_back(normal);
  check(state().status != FocusState::Done, "five regular observations");
  const auto old = cache.prefix(4);
  addPair(history.back(), "th", 180);
  check(state().status == FocusState::Done && cache.freshAttempts(1, "th") == 6 &&
        cache.prefix(4) != old && cache.summaries().at("regular").keys == 5,
        "same ID with appended events invalidates snapshots, updates summaries and graduates at six");
  auto current = cache.impact();
  current.bigrams["th"].excess = 9;
  current.bigrams["th"].impact = *status.startImpact;
  check(AdaptiveEngine::computeFocusStatus(Mode::Bigram, history, current, &cache).at("th").status != FocusState::Done,
        "nine milliseconds is still above the eight millisecond threshold");

  history.resize(2001);
  for (std::size_t i = 4; i < history.size(); ++i) history[i].id = std::to_string(i);
  cache.sync(history);
  const auto latest = cache.prefix(2000);
  for (std::size_t i = 1930; i < 2000; ++i) cache.prefix(i);
  check(cache.prefixCount() == 64 && cache.prefix(2000) == latest && cache.prefix(4) != old &&
        cache.prefixCount() == 64, "retain only the 64 latest prefix lengths");

  auto latency = sample("ed");
  latency.layout = KeyboardLayoutId::Colemak;
  addEvent(latency, 1, 'd', false, 300, 300);
  addPair(latency, "an", 300, 30);
  auto attempt = sample("ed");
  addEvent(attempt, 1, 'd', true, 0);
  addPair(attempt, "ik", 100, 30);
  const auto mixed = MetricsEngine::computeImpact({latency, attempt});
  const auto& ed = mixed.bigrams.at("ed");
  check(ed.cat == BigramCategory::SameFinger && ed.exp == 300 && mixed.letters.at('d').resSum == 0 &&
        mixed.categories.at(BigramCategory::SameFinger).expectedLatMs == 100,
        "attempt and clean latency can have distinct single categories");
  auto singleton = sample("");
  addPair(singleton, "ed", 100);
  const auto single = MetricsEngine::computeImpact({singleton});
  addPair(singleton, "ad", 100);
  double expected = 0;
  for (char c = 'a'; c <= 'z'; ++c) expected += WordBank::instance().bigramFrequency({c, 'd'});
  check(single.letters.at('d').fw == expected &&
        MetricsEngine::computeImpact({singleton}).letters.at('d').fw == expected, "fixed incoming frequency");
}

void testProbes() {
  AppSettings settings;
  settings.len = 40;
  const std::vector<SessionRecord> history(3);
  ImpactModel impact;
  AggregateStats raw;
  const auto draw = [&] {
    std::mt19937 rng(713);
    return wordsOf(BigramSessionGenerator().generate({settings, history, raw, impact, rng}).text);
  };
  const auto& words = WordBank::instance().words();
  std::vector<int> counts(words.size());
  std::mt19937 rng(713);
  const auto pieces = probeWords(40, &impact, words.size(), counts, [&] { return std::generate_canonical<double, 53>(rng); });
  check(pieces.size() == 40, "complete probe round");
  bool expanded = false;
  for (std::size_t i = 0; i < pieces.size(); ++i) {
    check(pieces[i].part == (i < 26 ? 'p' : 'e'), "assessment and exploration markers");
    if (i < 26) check(pieces[i].wordIndex < 1055, "assessment uses the original core");
    else expanded |= pieces[i].wordIndex >= 1055;
  }
  if (words.size() > WordBank::kCoreWordCount) check(expanded, "exploration can reach expanded dictionary");
  ImpactModel retestModel;
  retestModel.bigrams["qu"].needsRetest = true;
  retestModel.bigrams["qu"].excess = 25;
  retestModel.letters['z'].needsRetest = true;
  retestModel.letters['z'].excess = 25;
  std::vector<int> retestCounts(words.size());
  std::mt19937 retestRng(713);
  const auto mixedProbes = probeWords(40, &retestModel, words.size(), retestCounts,
                                      [&] { return std::generate_canonical<double, 53>(retestRng); }, false, Mode::Bigram);
  int generalExplore = 0;
  for (std::size_t i = 26; i < mixedProbes.size(); ++i) {
    check(mixedProbes[i].part == 'e', "exploration slice");
    if (mixedProbes[i].word.find("qu") == std::string::npos &&
        mixedProbes[i].word.find('z', 1) == std::string::npos) ++generalExplore;
  }
  check(generalExplore >= 7, "retest pools leave at least half of exploration to general uncertainty");
  auto marked = sample(std::string(24, 'a'));
  marked.parts = std::string(20, 'p') + "eett";
  for (int i = 0; i < 24; ++i) addEvent(marked, i, i == 20 ? 'x' : 'a', true, i * 900, i < 20 ? 200 : 900);
  const auto summary = MetricsEngine::computeSummary(marked);
  check(summary.probeChars == 20 && summary.probeAcc == 1 && summary.probeWpm == 60, "only p measures progress");
  marked.mode = Mode::Test;
  const auto mixedTest = MetricsEngine::computeSummary(marked);
  check(mixedTest.probeChars == 20 && mixedTest.probeAcc == 1 && mixedTest.probeWpm == 60,
        "mixed test data cannot contaminate probe metrics");
  const auto normal = draw();
  raw.bigrams["th"].n = 10000;
  check(draw() == normal, "unweighted historic counts cannot suppress exploration");
  for (char a = 'a'; a <= 'm'; ++a) {
    for (char b = 'a'; b <= 'z'; ++b) impact.bigrams[{a, b}].needsRetest = true;
  }
  const auto retest = draw();
  check(std::equal(normal.begin(), normal.begin() + 26, retest.begin()) && normal != retest,
        "26 frequency-only probes and 14 exploration probes");
  for (auto& [key, x] : impact.bigrams) x.n = 99;
  const auto decayed = draw();
  check(std::equal(normal.begin(), normal.begin() + 26, decayed.begin()) && retest != decayed,
        "decayed samples change exploration only");
}

void testMonteCarlo() {
  // Same seeded uniform stream and paired trials on both platforms.
  std::uint32_t seed = 20261221;
  auto record = sample("", Mode::Bigram);
  for (char a = 'a'; a <= 'z'; ++a) {
    for (char b = 'a'; b <= 'z'; ++b) addPair(record, std::string{a, b}, 0, 20);
  }
  int falseSelections = 0, detected = 0;
  for (int trial = 0; trial < 100; ++trial) {
    for (auto& ev : record.events) {
      seed = seed * 1664525U + 1013904223U;
      ev.latMs = 100 + std::floor(201.0 * seed / 4294967296.0);
    }
    const auto model = MetricsEngine::computeImpact({record});
    if (!AdaptiveEngine::selectAutoFocus(Mode::Bigram, {}, model).empty() ||
        !AdaptiveEngine::selectAutoFocus(Mode::Letter, {}, model).empty()) ++falseSelections;
    for (auto& ev : record.events) {
      if (ev.target == 'h' && record.text[static_cast<std::size_t>(ev.pos - 1)] == 't') *ev.latMs += 100;
    }
    const auto picks = AdaptiveEngine::selectAutoFocus(Mode::Bigram, {}, MetricsEngine::computeImpact({record}));
    if (std::find(picks.begin(), picks.end(), "th") != picks.end()) ++detected;
  }
  std::cout << "Z=(" << kLetterLatZ << "/" << kBigramLatZ << "/" << kErrZ
            << "), false=" << falseSelections << "/100, detected=" << detected << "/100\n";
  check(falseSelections <= 5 && detected >= 95, "uniform null and +100 ms th detection");
}

void testFocusAndPace() {
  ImpactModel model;
  model.letters['t'] = LetterImpact{};
  model.letters['t'].n = 30;
  model.letters['t'].excess = 20;
  model.letters['t'].impact = 3000;
  model.letters['t'].nEff = 30;
  model.letters['t'].excessLow = 15;
  model.letters['t'].impactLow = 2250;
  std::vector<SessionRecord> history(3);
  for (auto& session : history) session.focus = {"t"};
  auto drill = sample("");
  drill.drill = true;
  drill.focus = {"p"};
  history.insert(history.begin() + 1, drill);
  auto status = AdaptiveEngine::computeFocusStatus(Mode::Letter, history, model);
  check(status.size() == 1 && status.at("t").run == 3 && status.at("t").status == FocusState::Active,
        "drill does not break, increment or populate focus runs");
  const auto why = AdaptiveEngine::explainFocus(Mode::Letter, {"t"}, true, history, model).at("t");
  check(AdaptiveEngine::selectAutoFocus(Mode::Letter, history, model) == std::vector<std::string>{"t"} &&
        why.manual && why.secondsPerThousandWords == 3 && why.consecutiveSessions == 3,
        "focus ranks and explanations");

  auto tied = model;
  tied.letters['e'] = tied.letters.at('t');
  const auto ranked = AdaptiveEngine::rankImpact(Mode::Letter, tied);
  check(ranked.size() == 2 && ranked[0].key == "e" && ranked[1].key == "t", "lexical impact tie break");

  ImpactModel halfway;
  auto& item = halfway.letters['e'];
  item.n = 1;
  item.exLatSigned = 2.5;
  item.exErr = 2.5;
  item.impact = 1250.0;
  const auto details = AdaptiveEngine::explainFocus(Mode::Letter, {"e"}, false, {}, halfway).at("e");
  check(details.latencyDeltaMs == 2.5 && details.errorCostMs == 2.5 &&
        details.secondsPerThousandWords == 1.25 && details.consecutiveSessions == 0,
        "focus explanation keeps full precision for localization");
  item.impact = std::numeric_limits<double>::infinity();
  check(AdaptiveEngine::explainFocus(Mode::Letter, {"e"}, false, {}, halfway).at("e").secondsPerThousandWords == 0,
        "non-finite focus metrics display as zero");
  history.push_back(history.back());
  status = AdaptiveEngine::computeFocusStatus(Mode::Letter, history, model);
  check(status.at("t").run == 4 && status.at("t").status == FocusState::Rest &&
        AdaptiveEngine::selectAutoFocus(Mode::Letter, history, model).empty(), "focus rests after four sessions");
  history.push_back(sample(""));
  check(AdaptiveEngine::computeFocusStatus(Mode::Letter, history, model).at("t").status == FocusState::Past,
        "an item without a weak starting baseline becomes past after leaving focus");

  // The slow ending e is compared with the pooled median.
  auto baseline = sample("te at at at at at at at");
  addEvent(baseline, 1, 'e', true, 1000, 1000);
  for (int i = 0; i < 7; ++i) addEvent(baseline, 4 + 3 * i, 't', true, 1100 + i * 100, 100);
  check(MetricsEngine::computeImpact({baseline}).letters.at('e').excess > 10, "weak historical baseline");
  auto targeted = sample("");
  addPair(targeted, "te", 70, 24);
  targeted.focus = {"e"};
  std::vector<SessionRecord> solved{baseline, targeted};
  const auto done = AdaptiveEngine::computeFocusStatus(Mode::Letter, solved, MetricsEngine::computeImpact(solved));
  check(done.at("e").status == FocusState::Done && done.at("e").excluded, "focus completion below 40% impact");
  solved.resize(8);
  check(!AdaptiveEngine::computeFocusStatus(Mode::Letter, solved, MetricsEngine::computeImpact(solved)).at("e").excluded,
        "completed item leaves exclusion after six same-mode sessions");

  AppSettings settings;
  std::vector<SessionRecord> paced;
  std::unordered_map<std::string, SessionSummary> summaries;
  const auto push = [&](std::string id, Mode mode, double speed, double accuracy,
                        std::optional<double> pace, bool isDrill = false) {
    auto record = sample("", mode);
    record.id = id;
    record.pace = pace;
    record.drill = isDrill;
    paced.push_back(std::move(record));
    auto& s = summaries[id];
    s.wpm = speed;
    s.acc = accuracy;
  };
  const auto pace = [&](Mode mode) { return AdaptiveEngine::computeAutoPace(mode, settings, paced, summaries); };
  check(pace(Mode::Letter) == 41, "empty pace starts at 103% of 40");
  push("l1", Mode::Letter, 100, 0.98, std::nullopt);
  push("b1", Mode::Bigram, 40, 0.99, std::nullopt);
  push("b2", Mode::Bigram, 60, 0.99, std::nullopt);
  check(pace(Mode::Letter) == 62 && pace(Mode::Bigram) == 62, "cold cross-mode fallback and upper median");
  push("l2", Mode::Letter, 100, 0.94, 100);
  check(pace(Mode::Letter) == 95 && pace(Mode::Bigram) == 62, "same-mode step down");
  push("l3", Mode::Letter, 100, 0.95, 95);
  check(pace(Mode::Letter) == 92, "pace respects 92% floor");
  push("l4", Mode::Letter, 100, 0.9597, 92);
  check(pace(Mode::Letter) == 100, "rounded target acceptance rebounds to median");
  push("l5", Mode::Letter, 100, 0.9697, 100);
  check(pace(Mode::Letter) == 100, "single strong session keeps pace");
  push("dl", Mode::Letter, 500, 0.4, 500, true);
  push("l6", Mode::Letter, 100, 0.98, 100);
  check(pace(Mode::Letter) == 105, "two-session rise ignores drills");
  push("l7", Mode::Letter, 100, 0.98, 117);
  push("l8", Mode::Letter, 100, 0.98, 117);
  check(pace(Mode::Letter) == 118, "rise respects the 118% ceiling");
  push("high", Mode::Letter, 100, 0.5, 300);
  check(pace(Mode::Letter) == 118, "step down also respects the ceiling");
  paced.clear();
  push("slow", Mode::Letter, 5, 0.99, 3);
  check(pace(Mode::Letter) == 15, "low-speed rebound cannot invert pace bounds");
  push("slow2", Mode::Letter, 5, 0.99, 15);
  push("slow3", Mode::Letter, 5, 0.99, 15);
  check(pace(Mode::Letter) == 15, "low-speed rise cannot invert pace bounds");
  settings.paceLock = 33;
  check(pace(Mode::Bigram) == 33, "manual pace lock");
}

void testGenerators() {
  std::vector<WordPiece> items{{"aa", 't', 0}, {"aa", 'p', 0}, {"bb", 't', 1}, {"cc", 'p', 2}};
  ISessionGenerator::separateAdjacent(items);
  check(std::adjacent_find(items.begin(), items.end(),
                          [](const auto& a, const auto& b) { return a.word == b.word; }) == items.end(),
        "duplicates separate where a valid exchange exists");
  check(items[3].word == "aa" && items[3].part == 'p' && items[3].wordIndex == 0,
        "word swapping preserves part and index");
  const auto [text, parts] = ISessionGenerator::buildTextAndParts({{"ab", 't'}, {"c", 'p'}});
  check(text == "ab c" && parts == "tttp", "space inherits its word's part");

  AppSettings settings;
  std::vector<SessionRecord> sessions(5);
  for (auto& s : sessions) s.drill = true;
  const AggregateStats aggregate;
  const ImpactModel impact;
  std::mt19937 rng(713);
  const GeneratorContext ctx{settings, sessions, aggregate, impact, rng};
  auto letter = createSessionGenerator(Mode::Letter);
  const auto cold = letter->generate(ctx);
  auto coldWords = wordsOf(cold.text);
  check(cold.cold && coldWords.size() == 40 && cold.parts == std::string(cold.text.size(), 'p'),
        "cold sessions ignore drills and use probe words");
  for (const auto& w : coldWords) {
    check(std::count(coldWords.begin(), coldWords.end(), w) <= kWordCap, "practice word cap");
  }

  settings.manualBigram = {"th"};
  settings.len = 20;
  settings.focusStrength = "standard";
  const auto bigram = createSessionGenerator(Mode::Bigram)->generate(ctx);
  int targetWords = 0;
  std::size_t offset = 0;
  for (const auto& w : wordsOf(bigram.text)) {
    if (bigram.parts.at(offset) == 't') {
      ++targetWords;
      check(w.find("th") != std::string::npos, "target bigram is present");
    }
    offset += w.size() + 1;
  }
  check(targetWords == 14 && bigram.manual && !bigram.cold && bigram.why.contains("th"),
        "manual practice targets 70% of words");

  for (const int len : {10, 11, 12}) {
    for (const auto mode : {Mode::Letter, Mode::Bigram}) {
      auto shortSettings = settings;
      shortSettings.len = len;
      shortSettings.manualLetter = {"e"};
      shortSettings.focusStrength = "max";
      const auto g = createSessionGenerator(mode)->generate({shortSettings, sessions, aggregate, impact, rng});
      int probes = 0;
      for (std::size_t j = 0; j < g.text.size(); ++j)
        if ((!j || g.text[j-1] == ' ') && g.parts[j] == 'p') ++probes;
      check(probes >= 6 && wordsOf(g.text).size() == static_cast<std::size_t>(len), "short practice reserves six common words");
    }
  }
  settings.manualBigram = {"lk"};
  settings.len = 200;
  const auto scarce = BigramSessionGenerator().generate(ctx);
  const auto scarceWords = wordsOf(scarce.text);
  check(scarceWords.size() == 200 && scarce.parts.find('p') != std::string::npos &&
        scarce.parts.find('t') != std::string::npos, "scarce lk pool falls back to probes");
  for (const auto& word : scarceWords) {
    check(std::count(scarceWords.begin(), scarceWords.end(), word) <= 2, "hard cap includes fallback probes");
  }
  settings.manualBigram = {"lk", "th"};
  settings.len = 40;
  const auto mixed = BigramSessionGenerator().generate(ctx);
  offset = 0;
  targetWords = 0;
  for (const auto& word : wordsOf(mixed.text)) {
    if (mixed.parts.at(offset) == 't') ++targetWords;
    offset += word.size() + 1;
  }
  check(targetWords == 28, "secondary focus fills the exhausted lk target share before probes");
  const auto standard = createSessionGenerator(Mode::Test)->generate(ctx);
  const auto standardWords = wordsOf(standard.text);
  check(standardWords.size() == 360 && standard.parts == std::string(standard.text.size(), 'p'),
        "standard test length and probe parts");
  const auto& bank = WordBank::instance().words();
  for (const auto& w : standardWords) {
    check(std::find(bank.begin(), bank.begin() + 360, w) != bank.begin() + 360, "test uses first 360 words");
  }

  auto many = sample("aa ab ac ad ae af ag ah ai aj ak al am an ao ap aq ar as at au av");
  for (int index = 0; index < 22; ++index) {
    addEvent(many, index * 3 + 1, many.text.at(static_cast<std::size_t>(index * 3 + 1)), true,
             1000 * index, 500 + index);
  }
  addEvent(many, 64, 'x', false, 22000);
  const auto selected = DrillSessionGenerator(many, {}).generate(ctx);
  auto actual = wordsOf(selected.text);
  auto expectedWords = selected.drillWords;
  check(expectedWords.size() == 20 && expectedWords.front() == "av" && expectedWords.back() == "ac",
        "top 20 retain errors then worst delays");
  std::sort(expectedWords.begin(), expectedWords.end());
  std::sort(actual.begin(), actual.end());
  check(actual == expectedWords, "drill metadata matches the exact selected words");

  auto source = sample("bad word", Mode::Bigram);
  source.focus = {"ba"};
  addEvent(source, 0, 'x', true, 0);
  const auto drill = DrillSessionGenerator(source, {}, Mode::Bigram).generate(ctx);
  const auto drillWords = wordsOf(drill.text);
  check(drill.mode == Mode::Bigram && drill.drill && drillWords.size() == 20 &&
        drill.parts == std::string(drill.text.size(), 't') && drill.focus == source.focus &&
        drill.drillWords == std::vector<std::string>{"bad"} &&
        std::find(drillWords.begin(), drillWords.end(), "bad") != drillWords.end(), "20-word drill generation");
  source.mode = Mode::Test;
  check(DrillSessionGenerator(source, {}).generate(ctx).mode == Mode::Letter &&
        DrillSessionGenerator(source, {}, Mode::Test).generate(ctx).mode == Mode::Letter &&
        DrillSessionGenerator(source, {}, Mode::Bigram).generate(ctx).mode == Mode::Bigram,
        "drills from test records use the requested practice mode");
}

void testTypingController() {
  GeneratedSession practice;
  practice.text = "ab";
  practice.parts = "tp";
  practice.focus = {"a"};
  practice.manual = true;
  TypingController::Clock::time_point now;
  TypingController controller([&] { return now; });
  controller.startNewSession(practice, 50);
  const auto firstId = controller.currentRecord().id;
  check(controller.state() == SessionState::Ready && !controller.canAdvanceAfterDone() &&
        !controller.handlePrintableKey(' ').accepted && !controller.handleBackspace().accepted,
        "ready space and backspace are ignored");
  const auto wrong = controller.handlePrintableKey('b');
  check(wrong.accepted && !wrong.correct && wrong.expected == 'a' && wrong.pos == 0 &&
        controller.state() == SessionState::Running && controller.lastKeyWrong() &&
        controller.firstTryMarks()[0] == false, "wrong keys stop the cursor");
  now += 50ms;
  check(controller.handleBackspace().accepted && controller.cursorPos() == 0 &&
        controller.lastKeyWrong() && controller.liveMetrics().acc == 0, "backspace records without changing accuracy");
  now += 50ms;
  check(controller.handlePrintableKey('a').correct && controller.cursorPos() == 1 &&
        controller.firstTryMarks()[0] == false && !controller.lastKeyWrong(), "correct retry preserves first attempt");
  now += 123450us;
  const auto final = controller.handlePrintableKey('b');
  check(final.finished && controller.state() == SessionState::Done && !controller.canAdvanceAfterDone() &&
        !controller.handlePrintableKey('x').accepted && !controller.handleBackspace().accepted,
        "completed input is guarded");
  const auto record = controller.finalizeRecord();
  check(record.pos == 2 && record.events.size() == 4 && record.startedAtMs > 0 && record.paceKeep == 1.0 &&
        record.events[1].isBackspace && !record.events[2].firstTry && !record.events[2].latMs &&
        record.events[3].latMs == 123.5 && record.events[1].dtMs == 50.0 &&
        record.events[0].dtMs == 0.0, "record event flags and timing");
  now += 499ms;
  check(!controller.canAdvanceAfterDone(), "completion remains guarded at 499 ms");
  now += 1ms;
  check(controller.canAdvanceAfterDone(), "500 ms completion guard expires");
  controller.restartSameText();
  check(controller.state() == SessionState::Ready && controller.generated().text == "ab" &&
        controller.currentRecord().id != firstId && controller.currentRecord().events.empty() &&
        !controller.firstTryMarks()[0] && controller.currentRecord().pace == 50 &&
        controller.currentRecord().focus == practice.focus, "restart clears progress and preserves generation");
}

void testTimeoutAndActiveCap() {
  GeneratedSession test;
  test.mode = Mode::Test;
  test.text.assign(100, 'a');
  test.parts.assign(test.text.size(), 'p');
  TypingController::Clock::time_point now;
  const auto clock = [&] { return now; };
  TypingController shortRun(clock), shortOnKey(clock), validRun(clock), practice(clock);
  shortRun.startNewSession(test, 60);
  shortOnKey.startNewSession(test, 60);
  validRun.startNewSession(test, 60);
  for (int i = 0; i < 9; ++i) check(shortRun.handlePrintableKey('a').correct, "short test input");
  check(shortOnKey.handlePrintableKey('a').correct, "short test starts with a printable key");
  for (int i = 0; i < 10; ++i) check(validRun.handlePrintableKey('a').correct, "valid test input");
  check(near(validRun.liveMetrics().wpm, 60), "first two seconds use a two-second denominator");
  validRun.handlePrintableKey('x');
  validRun.handleBackspace();
  check(!shortRun.checkTestTimeout() && !validRun.currentRecord().pace, "test pace off and timer pending");

  const auto shortId = shortRun.currentRecord().id;
  test.mode = Mode::Letter;
  practice.startNewSession(test, 100);
  practice.handlePrintableKey('a');
  now += 60ms;
  check(near(practice.paceVisualPosition(), 0.5) && practice.paceTargetPos() == 0,
        "visual pacer moves between statistical ticks");
  now += 2040ms;
  check(near(practice.paceVisualPosition(), 100.0 / 6.0), "visual pacer freezes at the active cap");
  check(near(validRun.liveMetrics().wpm, 120000.0 / 2100.0), "test WPM counts only successful keys over wall time");
  check(practice.paceTargetPos() == 16, "pending pace time stops at the 2-second cap");
  practice.handlePrintableKey('a');
  check(practice.currentRecord().events.back().latMs.value_or(0) > kLatencyCapMs &&
        near(practice.liveMetrics().wpm, 6) && practice.currentRecord().paceKeep == 0.5,
        "record raw latency, cap active WPM and count on-pace characters");

  now = TypingController::Clock::time_point{} + 59999ms;
  check(!shortRun.checkTestTimeout() && shortRun.liveMetrics().remainingSec == 1, "one ms before the deadline");
  now += 1ms;
  check(!shortRun.handleBackspace().accepted && shortRun.state() == SessionState::Running,
        "backspace leaves the expiry for the timer to report");
  check(shortRun.checkTestTimeout() && shortRun.state() == SessionState::Ready &&
        shortRun.currentRecord().id != shortId && shortRun.currentRecord().events.empty() &&
        shortRun.cursorPos() == 0 && !shortRun.checkTestTimeout() && shortRun.handlePrintableKey('a').accepted,
        "60-second test discards nine characters and starts over");
  const auto lateKey = shortOnKey.handlePrintableKey('a');
  check(lateKey.finished && lateKey.discardedTooShort && !lateKey.accepted &&
        shortOnKey.state() == SessionState::Ready && shortOnKey.cursorPos() == 0,
        "printable input at the deadline reports the discard to the caller");
  check(validRun.checkTestTimeout() && validRun.state() == SessionState::Done &&
        validRun.liveMetrics().remainingSec == 0 && !validRun.checkTestTimeout() &&
        near(validRun.liveMetrics().wpm, 2) && near(MetricsEngine::computeSummary(validRun.finalizeRecord()).wpm, 2),
        "60-second test retains ten characters and uses net WPM");

  practice.startNewSession(test, 100);
  practice.handlePrintableKey('a');
  check(practice.currentRecord().paceKeep == 1.0, "starting a new session resets pace counters");
}

} // namespace

int main() {
  try {
    GenerationV3 request;
    request.scope={KeyboardLayoutId::QwertyUs,"zh-shuangpin","microsoft"};
    request.focus={";"};
    auto g=generateV3(request);
    TypingController controller;
    controller.startNewSession(g,{});
    for (auto c:g.text) check(controller.handlePrintableKey(static_cast<unsigned char>(c)).correct,"v3 input");
    EngineV3 engine(request.scope);
    check(engine.append(controller.currentRecord()),"append v3");
    check(engine.impact().units.at(";").attempts>0,"semicolon");
    auto state=reduceFocus({},{5,1,0,Verdict::Ready});
    for (int i=0;i<26;++i) state=reduceFocus(state,{});
    check(state.phase==Phase::PendingVerify && state.pendingDay==5,"no evidence");
    check(reduceFocus(state,{5,4,0,Verdict::Fail}).phase==Phase::Active,"failed check");
    state=reduceFocus(state,{5,4,0,Verdict::Pass});
    check(state.phase==Phase::Done && state.dueDay==6,"verified");
    state=reduceFocus(state,{6,4,0,{}});
    check(state.phase==Phase::ReviewDue && reduceFocus(state,{6,4,0,Verdict::Fail}).phase==Phase::Relapsed,"review");
    testKeyboardAndBank();
    testKeyboardParity();
    testConfidence();
    testGraduationAndSlots();
    testProbes();
    testEvidenceAndCache();
  testLayouts();
    testMonteCarlo();
    testAggregateAndImpact();
    testSummaries();
    testFocusAndPace();
    testGenerators();
    testTypingController();
    testTimeoutAndActiveCap();
    std::cout << "All core algorithm, generator and typing controller checks passed.\n";
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}

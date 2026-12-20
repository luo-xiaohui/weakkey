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
  check(words.size() == 1055 && std::unordered_set(words.begin(), words.end()).size() == words.size(),
        "unique word count");
  std::uint64_t wordHash = 14695981039346656037ULL;
  const auto stepHash = [](std::uint64_t& hash, unsigned value) { hash = (hash ^ value) * 1099511628211ULL; };
  for (std::size_t i = 0; i < words.size(); ++i) {
    if (i != 0) stepHash(wordHash, ' ');
    const auto& word = words[i];
    for (std::size_t j = 0; j < word.size(); ++j) {
      check(isLowerLetter(word[j]), "lowercase dictionary");
      stepHash(wordHash, static_cast<unsigned char>(word[j]));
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
  check(wordHash == 0xa4ffaef8e16acaccULL && frequencyHash == 0x86adcea56ccc65ULL && nonDefault == 400,
        "word order and all 400 bigram values");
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
  check(near(impact.meanIn, 100) && near(impact.medIn, 100) && near(impact.errCost, 450),
        "clean latency and small-sample correction cost");
  check(near(nt.errS, (nt.err + 10.0 * nt.catErr) / (nt.n + 10.0)) &&
        near(nt.impact, nt.freq * (nt.exLat + nt.exErr)), "impact smoothing and weighting");

  auto initial = sample("no");
  addEvent(initial, 0, 'o', true, 0);
  const auto first = MetricsEngine::aggregate({initial});
  check(first.bigrams.at("no").n == 1 && first.bigrams.at("no").errRate() == 1.0,
        "word-initial swap receives a sample");
  check(MetricsEngine::computeImpact({initial}).bigrams.empty(), "impact samples word-internal transitions");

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

void testFocusAndPace() {
  ImpactModel model;
  model.letters['t'] = LetterImpact{};
  model.letters['t'].n = 30;
  model.letters['t'].excess = 20;
  model.letters['t'].impact = 3000;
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
  targeted.focus = {"e"};
  std::vector<SessionRecord> solved{baseline, targeted};
  const auto done = AdaptiveEngine::computeFocusStatus(Mode::Letter, solved, {});
  check(done.at("e").status == FocusState::Done && done.at("e").excluded, "focus completion below 40% impact");
  solved.resize(8);
  check(!AdaptiveEngine::computeFocusStatus(Mode::Letter, solved, {}).at("e").excluded,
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
  settings.len = 10;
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
  check(targetWords == 7 && bigram.manual && !bigram.cold && bigram.why.contains("th"),
        "manual practice targets 70% of words");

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
        shortRun.currentRecord().id == shortId && shortRun.currentRecord().events.size() == 9 &&
        shortRun.cursorPos() == 9 && !shortRun.checkTestTimeout() && !shortRun.handlePrintableKey('a').accepted,
        "60-second test discards nine characters and waits for a new session");
  const auto lateKey = shortOnKey.handlePrintableKey('a');
  check(lateKey.finished && lateKey.discardedTooShort && !lateKey.accepted &&
        shortOnKey.state() == SessionState::Ready && shortOnKey.cursorPos() == 1,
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
    testKeyboardAndBank();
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

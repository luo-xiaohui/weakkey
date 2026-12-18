#include "test_support.hpp"

#include "core/adaptive_engine.hpp"
#include "core/custom_text_generator.hpp"
#include "core/metrics_engine.hpp"
#include "core/training_policy.hpp"
#include "core/typing_controller.hpp"
#include "storage/import_service.hpp"
#include "storage/sqlite_repository.hpp"

#include <algorithm>
#include <iostream>

using namespace weakkey::core;
using namespace weakkey::storage;
using namespace weakkey::test;

namespace {

void controls() {
  const auto policy = trainingPolicy(Mode::Custom);
  require(!policy.contributesImpact && !policy.contributesColdStart && !policy.contributesRotation &&
          !policy.contributesPace && !policy.contributesProbe, "custom training policy");
  AppSettings settings;
  settings.layout = KeyboardLayoutId::Dvorak;
  std::mt19937 rng(42);
  const auto generated = CustomTextGenerator({" \tHi,\n   A9!\r "}).generate({settings, {}, {}, {}, rng});
  require(generated.mode == Mode::Custom && generated.layout == settings.layout &&
          generated.text == "Hi, A9!" && generated.parts == "ccccccc" && generated.focus.empty() &&
          !generated.manual && !generated.cold && !generated.drill, "custom generator");
  require(CustomTextGenerator::normalize({" X!?  1\tY ", false, false, false}) == "x  1 y" &&
          CustomTextGenerator::normalize({"🚀\t\r\n"}).empty() &&
          CustomTextGenerator::normalize({std::string(10001, 'X')}).size() == 10000, "normalization limits");

  auto custom = createSessionGenerator(Mode::Custom, {"ABC 1!", false, false});
  require(custom->generate({settings, {}, {}, {}, rng}).text == "abc 1", "custom factory request");

  TypingController controller;
  controller.startNewSession(generated, {});
  require(!controller.handlePrintableKey(' ').accepted && controller.cursorPos() == 0, "ready space guard");
  const auto miss = controller.handlePrintableKey(U'🚀');
  require(miss.accepted && !miss.correct && miss.typed == U'🚀', "Unicode miss");
  for (char c : generated.text)
    require(controller.handlePrintableKey(static_cast<unsigned char>(c)).correct, "custom input");
  const auto record = controller.finalizeRecord();
  require(controller.state() == SessionState::Done && record.events.front().dtMs == 0 &&
          record.events.front().tsMs == 0 && !record.events.front().latMs &&
          record.events.front().typed == U'🚀' && record.layout == settings.layout, "timing and layout");
  auto space = generated;
  space.text = " A";
  space.parts = "cc";
  controller.startNewSession(space, {});
  require(controller.handlePrintableKey(' ').correct && controller.cursorPos() == 1, "leading space target");
}

using History = std::vector<SessionRecord>;

void compare(const History& original, const History& mixed, HistoryCache& cache) {
  const auto before = MetricsEngine::computeImpact(original);
  const auto after = MetricsEngine::computeImpact(mixed);
  require(before == after, "impact changed");
  const auto aggregate = MetricsEngine::aggregate(original);
  require(aggregate == MetricsEngine::aggregate(mixed), "aggregate changed");
  HistoryCache baseline;
  baseline.sync(original);
  cache.sync(mixed);
  require(cache.summaries().size() == mixed.size(), "cache did not track history");
  for (auto mode : {Mode::Letter, Mode::Bigram}) {
    const auto oldStatus = AdaptiveEngine::computeFocusStatus(mode, original, before);
    const auto newStatus = AdaptiveEngine::computeFocusStatus(mode, mixed, after, &cache);
    require(oldStatus == newStatus && oldStatus == AdaptiveEngine::computeFocusStatus(mode, mixed, after),
            "focus status changed");
    const auto prefixes = cache.prefixCount();
    require(AdaptiveEngine::selectAutoFocus(mode, original, before) ==
            AdaptiveEngine::selectAutoFocus(mode, mixed, after, &cache), "auto focus changed");
    require(prefixes == cache.prefixCount(), "duplicate prefix computation");
    require(AdaptiveEngine::computeAutoPace(mode, {}, original, baseline.summaries()) ==
            AdaptiveEngine::computeAutoPace(mode, {}, mixed, cache.summaries()), "pace changed");
    const auto key = mode == Mode::Letter ? "e" : "he";
    const auto a = MetricsEngine::buildItemDetail(original, mode == Mode::Letter, key);
    const auto b = MetricsEngine::buildItemDetail(mixed, mode == Mode::Letter, key);
    require(a == b, "detail changed");
    AppSettings settings;
    std::mt19937 first(123), second(123);
    auto generator = createSessionGenerator(mode);
    const auto x = generator->generate({settings, original, aggregate, before, first});
    const auto y = generator->generate({settings, mixed, aggregate, after, second, &cache});
    require(x.cold == y.cold && x.text == y.text && x.parts == y.parts && x.why == y.why &&
            x.focus == y.focus, "cold start, explanation or probe sampling changed");
  }
}

void isolation() {
  auto parsed = BackupCodec::parseBackupJson(readFile("tests/fixtures/synthetic_regression.json"));
  require(parsed.ok() && parsed.sessions.size() == 6, "public fixture");
  const auto& original = parsed.sessions;
  History mixed = original;
  History custom;
  for (int i = 0; i < 100; ++i) {
    auto record = original.front();
    record.mode = Mode::Custom;
    record.id = "custom-" + std::to_string(i);
    record.startedAtMs = original[static_cast<std::size_t>(i) % original.size()].startedAtMs + i + 1;
    record.parts.assign(record.text.size(), 'c');
    record.focus.clear();
    record.pace = 500;
    for (auto& event : record.events) if (event.latMs) event.latMs = 25;
    custom.push_back(record);
    mixed.push_back(record);
  }
  const auto chronological = [](const auto& a, const auto& b) { return a.startedAtMs < b.startedAtMs; };
  std::sort(mixed.begin(), mixed.end(), chronological);
  HistoryCache cache;
  compare(original, original, cache);
  compare(original, mixed, cache);
  require(cache.prefixCount() > 0 && !cache.summaries().at("custom-0").probeWpm, "custom probe leakage");
  compare({}, custom, cache);
  History early{original[0], original[1]};
  custom.insert(custom.begin(), early.begin(), early.end());
  compare(early, custom, cache);
  TestDirectory temp;
  const auto file = (temp.path / "history.db").string();
  {
    SqliteSessionRepository repo(file);
    std::mt19937 rng(54321);
    std::shuffle(mixed.begin(), mixed.end(), rng);
    const auto report = ImportService::importJson(repo, BackupCodec::exportBackupJson(mixed));
    require(report.ok() && report.insertedIds.size() == 106, "shuffled import");
    compare(original, repo.loadAllSessions(), cache);
  }
  {
    SqliteSessionRepository repo(file);
    compare(original, repo.loadAllSessions(), cache);
    for (int i = 0; i < 100; ++i) {
      require(repo.deleteSession("custom-" + std::to_string(i)), "delete custom");
      if (i == 49) compare(original, repo.loadAllSessions(), cache);
    }
    compare(original, repo.loadAllSessions(), cache);
    require(repo.loadAllSessions() == original, "deletion changed original sessions");
  }
}

} // namespace

int main() {
  try {
    controls();
    isolation();
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}

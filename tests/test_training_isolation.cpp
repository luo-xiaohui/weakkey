#include <chrono>
#include "core/keyboard_layout.hpp"
#include <sstream>
#include <fstream>
#include <filesystem>
#include <iomanip>
#include "core/wordlist_codec.hpp"
#include "core/deterministic_math.hpp"
#include "core/session_generator.hpp"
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
  require(record.displayText == generated.text, "unprepared display text");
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
  require(cache.impact() == before, "cached baseline changed");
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
  History other = original;
  for (std::size_t i = 0; i < other.size(); ++i) {
    if (i % 2) other[i].source = "sandbox";
    else {
      other[i].track = "zh-quanpin";
      other[i].schemeId = "quanpin";
    }
  }
  compare({}, other, cache);
  for (auto& s : other) s.id += "-other";
  other.insert(other.begin(), original.begin(), original.end());
  compare(original, other, cache);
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

void plateau() {
  for (int limit : {4, 8}) {
    TrainingEngineV3 engine;
    SessionRecord s;
    s.text = "a";
    s.focus = {"a"};
    s.events = {{0, 'a', U'a', true, true, false, 0, 300., 0}};
    for (int i = 1; i <= limit; ++i) {
      if (limit == 8) s.events.front().latMs = 300. - i;
      require(engine.append(s) && engine.capsules().at("a").flags.resting == (i == limit),
              "plateau threshold");
    }
    s.focus.clear();
    s.drill = true;
    engine.append(s);
    s.drill = false;
    for (int i = 1; i <= 4; ++i)
      require(engine.append(s) && engine.capsules().at("a").flags.resting == (i < 4), "rest expiry");
  }
}

void testV3() {
  plateau();
  ParseOptions options;
  options.sandbox=true;
  auto bank=parseWordlistPreview("\u96f6\n\u4e2d\u56fd\n\u4eca\u5929",options).wordBankRecord;
  GenerationV3 custom;
  custom.scope={KeyboardLayoutId::QwertyUs,"zh-shuangpin","microsoft"};
  custom.drillWords={"l;"};
  auto gCustom=generateV3(custom,bank);
  TypingController input;
  input.startNewSession(gCustom,{});
  for (auto c:gCustom.text) require(input.handlePrintableKey(static_cast<unsigned char>(c)).correct,"custom input");
  EngineV3 ordinary(custom.scope),sandbox(gCustom.scope);
  require(!ordinary.append(input.currentRecord()) && sandbox.append(input.currentRecord()),"bank partition");
  require(sandbox.impact().units.contains("in_syllable:l;"),"drill channel");
  TrainingEngineV3 training;
  for (unsigned i=0;i<6;++i) {
    GenerationV3 r;
    r.seed=i;
    if (i==0) r.focus={"a"};
    auto round=nextSessionV3(training,r);
    input.startNewSession(round,{});
    auto record=input.currentRecord();
    for (std::size_t j=0;j<round.text.size();++j) {
      const char ch=round.text[j];
      record.events.push_back({static_cast<int>(j),ch,static_cast<char32_t>(ch),true,true,false,160.,160.,160.*static_cast<double>(j)});
    }
    require(training.append(record),"scoped append");
    require(training.capsules().at("a").phase==(i<5?Phase::PendingVerify:Phase::Done),"holdout timing");
  }
  training.advanceClock(86400000,1);
  training.advanceClock(0,0);
  require(training.capsules().at("a").phase==Phase::ReviewDue,"clock watermark");

  std::ifstream file(std::filesystem::path(__FILE__).parent_path()/"fixtures/golden_v3_engine.json");
  require(file.good(),"open v3 fixture");
  std::map<std::string,std::string> expected;
  for (std::string line;std::getline(file,line);) {
    std::istringstream in(line);
    std::string k,v;
    char colon;
    if (in>>std::quoted(k)>>colon>>std::quoted(v)) expected[k]=v;
  }
  const auto d=weakkey::v3::KeyDomain::shuangpin27();
  for (int i=0;i<4;++i) {
    auto layout=static_cast<KeyboardLayoutId>(i);
    std::string leaves;
    for (int a=0;a<d.size();++a) for (int b=0;b<d.size();++b) {
      int leaf=physicalLeaf(static_cast<char>(d.scalarAt(a)),static_cast<char>(d.scalarAt(b)),layout);
      require(leaf>=0 && leaf<13,"leaf range");
      leaves+="0123456789abc"[leaf];
    }
    require(leaves==expected[layoutToString(layout)],layoutToString(layout).c_str());
  }
  for (std::string scheme:{"none","quanpin","xiaohe","ziranma","microsoft","sogou","abc"}) {
    GenerationV3 request;
    request.scope.schemeId=scheme;
    request.scope.track=scheme=="none"?"en":scheme=="quanpin"?"zh-quanpin":"zh-shuangpin";
    request.focus={";"};
    request.count=10;
    const auto g=generateV3(request);
    require(g.text==expected[scheme],("v3 "+scheme+" text "+g.text).c_str());
    require(g.prepared->keyToUnit.size()==g.text.size() && g.parts.size()==g.text.size(),"maps");
    TypingController controller;
    controller.startNewSession(g,{});
    auto s=controller.currentRecord();
    for (int i=0;i<static_cast<int>(s.text.size());++i)
    {
      const char ch=s.text[static_cast<std::size_t>(i)];
      s.events.push_back({i,ch,static_cast<char32_t>(ch),true,true,false,250.,130.+17*(i%10),250.*i});
    }
    EngineV3 cache(request.scope);
    require(cache.append(s),"append");
    auto model=cache.impact();
    std::ostringstream snapshot;
    snapshot<<std::hex<<std::setfill('0');
    for (auto& [id,u]:model.units) {
      snapshot<<id;
      for (double value:{u.baseline,u.predicted,u.latencyDeltaMs,u.errorCostMs,u.excessLowMs,
                         u.effectiveN,u.attempts,u.errors})
        snapshot<<std::setw(16)<<weakkey::v3::doubleToBits(value);
      snapshot<<u.tier;
    }
    require(sha256Hex(snapshot.str())==expected[scheme+"Digest"],("v3 numeric parity "+scheme).c_str());
  }
}

void testV3Performance() {
  using Clock=std::chrono::steady_clock;
  using Ms=std::chrono::duration<double,std::milli>;
  weakkey::v3::Lcg32 rng(42);
  auto makeRound=[&] {
    SessionRecord s;
    auto domain=weakkey::v3::KeyDomain::ascii26();
    for (int i=0;i<250;++i) s.text+=static_cast<char>(domain.scalarAt(rng.nextInt(domain.size())));
    for (int p=0;p<250;++p) {
      const char t=s.text[static_cast<std::size_t>(p)];
      s.events.push_back({p,t,static_cast<char32_t>(t),true,true,false,200.,100.+rng.nextInt(201),200.*p});
    }
    return s;
  };
  EngineV3 engine;
  for (int i=0;i<400;++i) engine.append(makeRound());
  require(engine.health().keystrokes==100000,"event count");
  std::vector<double> hot,tail;
  for (int i=0;i<100;++i) {
    auto next=makeRound();
    auto start=Clock::now();
    auto model=engine.impact();
    hot.push_back(Ms(Clock::now()-start).count());
    start=Clock::now();
    engine.append(next);
    auto appended=engine.impact();
    tail.push_back(Ms(Clock::now()-start).count());
    require(appended.health.keystrokes-model.health.keystrokes==250,"append delta");
  }
  std::sort(hot.begin(),hot.end());
  std::sort(tail.begin(),tail.end());
  std::cout<<"S2 P95 ms hot="<<hot[94]<<" append="<<tail[94]<<'\n';
  require(hot[94]<=5 && tail[94]<=20,"v3 cache p95");
}

int main() {
  try {
    testV3();
    testV3Performance();
    controls();
    isolation();
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}

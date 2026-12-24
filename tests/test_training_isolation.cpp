#include <chrono>
#include "core/keyboard_layout.hpp"
#include <sstream>
#include <fstream>
#include <filesystem>
#include <iomanip>
#include "core/wordlist_codec.hpp"
#include "core/deterministic_math.hpp"
#include "core/generated_code_packs.hpp"
#include "core/session_generator.hpp"
#include "test_support.hpp"

#include "core/adaptive_engine.hpp"
#include "core/custom_text_generator.hpp"
#include "core/metrics_engine.hpp"
#include "core/training_policy.hpp"
#include "core/typing_controller.hpp"
#include "storage/import_service.hpp"
#include "storage/sqlite_repository.hpp"
#include "storage/mini_json.hpp"

#include <algorithm>
#include <cmath>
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
    s.text = "na";
    s.focus = {"a"};
    s.events = {{1, 'a', U'a', true, true, false, 0, 300., 0}};
    for (int i = 1; i <= limit; ++i) {
      if (limit == 8) s.events.front().latMs = 900. * std::pow(.7, i);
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
  std::ifstream file(std::filesystem::path(__FILE__).parent_path()/"fixtures/golden_v3_engine.json");
  require(file.good(),"open v3 fixture");
  std::map<std::string,std::string> expected;
  const std::string raw((std::istreambuf_iterator<char>(file)),{});
  const auto fixture=weakkey::storage::json::parse(raw);
  for(const auto& [k,v]:*fixture.object()) expected[k]=*v.string();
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
  for (std::string scheme:{"none","quanpin","xiaohe","ziranma","microsoft","sogou","abc","code_symbols","code_cpp","code_python","code_jsts","code_java"}) {
    GenerationV3 request;
    request.scope.schemeId=scheme;
    request.scope.track=scheme.starts_with("code_")?"code":scheme=="none"?"en":scheme=="quanpin"?"zh-quanpin":"zh-shuangpin";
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
    s.pos=static_cast<int>(s.text.size());
    EngineV3 cache(request.scope);
    require(cache.append(s),"append");
    auto model=cache.impact();
    std::ostringstream snapshot;
    snapshot<<std::hex<<std::setfill('0');
    for (auto& [id,u]:model.units) {
      snapshot<<id;
      for (double value:{u.baseline,u.predicted,u.latencyDeltaMs,u.errorCostMs,u.excessLowMs,
                         u.effectiveN,u.attempts,u.errors,u.savedSecPerK,double(u.hasSamples)})
        snapshot<<std::setw(16)<<weakkey::v3::doubleToBits(value);
      snapshot<<u.tier;
    }
    require(sha256Hex(snapshot.str())==expected[scheme+"Digest"],("v3 numeric parity "+scheme).c_str());
  }
}

// Fixture shared with web/tests/parity.test.mjs. Both clients must build the same rounds.
void sharedRounds() {
  std::ifstream file(std::filesystem::path(__FILE__).parent_path()/"fixtures/golden_v3_rounds.json");
  require(file.good(),"open round fixture");
  const std::string raw((std::istreambuf_iterator<char>(file)),{});
  const auto root=weakkey::storage::json::parse(raw);
  const auto bank=parseWordlistPreview("algorithm\nmutex\npipeline\nscheduler\nthroughput\nallocator\ncoroutine\n"
      "serialize\ntemplate\nlatency\ncache\nkernel\nthread\nsocket\nbuffer\npointer\nvector\nclosure\niterator\n"
      "promise\nregister\ncompile\nlinker\nassembly\nprotocol\npacket\nrouter\ngateway\ncluster\nreplica").wordBankRecord;
  std::size_t checked=0;
  for(const auto& [name,row]:*root.object()) {
    std::vector<std::string> key;
    std::istringstream in(name);
    for(std::string part;std::getline(in,part,'/');) key.push_back(part);
    if(key[0]=="affix") {
      const auto g=generateAffixRound(static_cast<std::uint32_t>(std::stoi(key[2])),std::stoi(key[1]));
      std::string focus;
      for(const auto& id:g.focus) focus+=(focus.empty()?"":" ")+id;
      require(g.text==*(*row.array())[0].string() && focus==*(*row.array())[1].string() && g.highlightMask.size()==g.text.size(),
              ("shared affix round "+name).c_str());
      ++checked;
      continue;
    }
    GenerationV3 req;
    const bool deck=key[0]=="deck";
    req.scope.schemeId=deck?"none":key[0];
    req.scope.track=deck?"en":key[0]=="quanpin"?"zh-quanpin":key[0].starts_with("code_")?"code":key[0].starts_with("keys_")?"keys":"zh-shuangpin";
    if(key[1]=="test") req.mode=Mode::Test;
    else req.count=std::stoi(key[1]);
    req.seed=static_cast<std::uint32_t>(std::stoi(key[2]));
    if(key.size()==5) req.strength=key[4];
    if(key.size()>=4) req.focus={key[0]=="quanpin"?"h":key[0]=="xiaohe"?"final:s:ong":key[0]=="microsoft"?";":key[0].starts_with("keys_")?"s":"sym:("};
    const auto g=deck?generateV3(req,bank):generateV3(req);
    require(g.text==*(*row.array())[0].string() && g.parts==*(*row.array())[1].string(),("shared round "+name).c_str());
    ++checked;
  }
  require(checked>100,"round fixture coverage");
  GenerationV3 review;
  review.count=12;
  review.states["a"].phase=Phase::ReviewDue;
  std::istringstream words(generateV3(review,parseWordlistPreview("alpha\nbeta").wordBankRecord).text);
  std::string last;
  int count=0;
  for(std::string w;words>>w;last=w,++count) require(w!=last,"a reserved word leaves two to alternate");
  require(count==12,"small review deck fills the round");
}

// A whole course: each round depends on everything typed before it, so any drift between the clients shows.
void sharedCourse() {
  std::ifstream file(std::filesystem::path(__FILE__).parent_path()/"fixtures/golden_v3_course.json");
  require(file.good(),"open course fixture");
  const std::string raw((std::istreambuf_iterator<char>(file)),{});
  const auto root=weakkey::storage::json::parse(raw);
  const std::map<std::string,std::pair<int,char>> setup{{"keys_random/letter",{30,'q'}},{"keys_smooth/letter",{30,'j'}},
      {"quanpin/letter",{30,'g'}},{"quanpin/bigram",{30,'g'}},{"xiaohe/letter",{30,'g'}},{"microsoft/bigram",{30,'k'}},
      {"code_cpp/letter",{100,'('}},{"code_symbols/bigram",{80,'='}},{"none/letter",{30,'b'}}};
  require(root.object()->size()==setup.size(),"course coverage");
  const auto hex=[](double value){
    std::ostringstream out;
    out<<std::hex<<std::setfill('0')<<std::setw(16)<<weakkey::v3::doubleToBits(value);
    return out.str();
  };
  constexpr const char* phases[]={"Active","PendingVerify","Done","ReviewDue","Relapsed"};
  constexpr const char* strengths[]={"standard","strong","max"};
  for(const auto& [name,rounds]:*root.object()) {
    const auto slash=name.find('/');
    const auto scheme=name.substr(0,slash);
    const auto [count,slow]=setup.at(name);
    ScopeKey scope{scheme=="xiaohe"?KeyboardLayoutId::Dvorak:KeyboardLayoutId::QwertyUs,scheme=="none"?"en":scheme=="quanpin"?"zh-quanpin":scheme.starts_with("code_")?"code":
        scheme.starts_with("keys_")?"keys":"zh-shuangpin",scheme,{}};
    TrainingEngineV3 eng(scope);
    int i=0;
    for(const auto& row:*rounds.array()) {
      ++i;
      const auto where=name+" round "+std::to_string(i);
      const auto expected=[&](std::size_t k){return *(*row.array())[k].string();};
      GenerationV3 req;
      req.mode=name.ends_with("letter")?Mode::Letter:Mode::Bigram;
      req.seed=static_cast<std::uint32_t>(i*7919);
      req.count=count;
      req.strength=strengths[i%3];
      if(i==12 && req.mode==Mode::Letter) req.focus={scope.track=="code"?"sym:;":"m"};
      const auto g=nextSessionV3(eng,req);
      require(g.text==expected(0),(where+" text").c_str());
      require(g.parts==expected(1),(where+" parts").c_str());
      std::string focus;
      for(const auto& k:g.focus) focus+=(focus.empty()?"":",")+k;
      require(focus==expected(2),(where+" focus "+focus).c_str());
      TypingController controller;
      controller.startNewSession(g,{});
      auto s=controller.currentRecord();
      s.pos=static_cast<int>(g.text.size());
      s.startedAtMs=i*43200000LL;
      s.drill=i==8;
      for(int p=0;p<s.pos;++p) {
        const char t=g.text[static_cast<std::size_t>(p)],before=p?g.text[static_cast<std::size_t>(p)-1]:' ';
        const double lat=120+(t*7+p*13+i*29)%60+(t==slow && i<10?110:0)+(before==' ' || before=='\n'?70:0);
        const bool slip=(p*31+i*17)%41==0;
        const char next=p+1<s.pos?g.text[static_cast<std::size_t>(p)+1]:'~';
        if(slip) s.events.push_back({p,t,static_cast<char32_t>(p%3==0 && next!=t?next:'~'),false,true,false,0,{},0,ShiftSide::L});
        if(slip && p%2) s.events.push_back({p,t,U'\b',false,false,true,0,{},0});
        s.events.push_back({p,t,static_cast<char32_t>(t),true,!slip,false,lat,slip?lat+400:lat,0,ShiftSide::L});
      }
      require(eng.append(s),(where+" append").c_str());
      std::string states;
      for(const auto& [k,c]:eng.capsules()) {
        const auto p=eng.progress(k);
        states+=(states.empty()?"":" ")+k+":"+phases[static_cast<int>(c.phase)]+":"+std::to_string(c.stage)+":"+std::to_string(c.dueDay)+
            ":"+std::to_string(int(c.flags.resting))+":"+std::to_string(c.checks.size())+":"+(p?hex(p->from)+hex(p->to):"-");
      }
      require(states==expected(3),(where+" states\n"+states+"\n"+expected(3)).c_str());
      const auto model=eng.metrics.impact();
      std::string snapshot=hex(model.health.medIn)+","+hex(model.health.errCost);
      for(const auto& [id,u]:model.units)
        snapshot+=id+hex(u.baseline)+hex(u.latencyDeltaMs)+hex(u.errorCostMs)+hex(u.savedSecPerK)+u.tier;
      require(sha256Hex(snapshot).substr(0,16)==expected(4),(where+" numbers").c_str());
    }
    require(i==18,"course length");
  }
}

void codeLengthDefault() {
  AppSettings s;
  s.rememberTrack();
  s.track="code";s.schemeId="code_cpp";
  s.restoreTrack();
  require(s.len==120,"new code default");
  s.len=40;s.codeLenMigrated=false;s.prefs("code").wordCount=40;
  s.migrateCodeLength();
  require(s.len==120 && s.prefs("code").wordCount==120,"old default replaced");
  s.len=40;s.rememberTrack();s.migrateCodeLength();
  require(s.len==40 && s.prefs("code").wordCount==40,"a later choice of 40 stays");
}

void focusSlots() {
  ImpactV3 impact;
  impact.scope={KeyboardLayoutId::QwertyUs,"zh-quanpin","quanpin"};
  const auto unit=[&](const char* id,double saved){
    auto& u=impact.units[id];
    u.tier="train";u.hasSamples=true;u.savedSecPerK=saved;u.excessLowMs=u.latencyDeltaMs=10;
  };
  unit("h",9);unit("dim:10",8);unit("i",5);unit("dim:27",7);unit("dim:43",1);
  require(selectFocusV3(impact,Mode::Letter)==std::vector<std::string>({"h","dim:27","dim:43"}),"one slot per key");
  impact.units.clear();
  impact.scope={KeyboardLayoutId::QwertyUs,"zh-shuangpin","xiaohe"};
  unit("i",9);unit("final:i:i",8);unit("h",2);
  require(selectFocusV3(impact,Mode::Letter)==std::vector<std::string>({"i","h"}),"one slot per slot key");
}

void releaseCoverage() {
  require(CustomTextGenerator::normalize({"foo-bar",true,false})=="foo bar","separator");
  require(prepareCodeText("  \t\n").targetKeys.empty(),"blank code");
  require(prepareCodeText("a"+std::string(3000,'\t')).targetKeys.size()==10000,"expanded tab cap");
  GenerationV3 req;
  for(const auto* pack:{"code_symbols","code_cpp","code_python","code_jsts","code_java"}) {
    TrainingEngineV3 engine({KeyboardLayoutId::QwertyUs,"code",pack,{}});
    const auto verifies=[](const GeneratedSession& g){
      return std::any_of(g.probePlan.begin(),g.probePlan.end(),[](const auto& e){return decodeProbe(e).held;});
    };
    for(unsigned i=1;i<=30 && (i<=3 || engine.capsules().at("sym:=").phase!=Phase::Done);++i) {
      req.seed=i;
      req.count=i<=3?200:40;
      req.focus=i<=3?std::vector<std::string>{"sym:="}:std::vector<std::string>{};
      const auto g=nextSessionV3(engine,req);
      if(i==6)require(verifies(g),"reserved verification");
      TypingController::Clock::time_point now{};
      TypingController input([&]{return now;});
      input.startNewSession(g,{});
      for(const auto c:g.text) {
        input.handlePrintableKey(static_cast<unsigned char>(c));
        now+=std::chrono::milliseconds(150);
      }
      auto s=input.finalizeRecord();
      s.startedAtMs=i*100000;
      require(engine.append(s),"real verification record");
      if(i==3)require(engine.capsules().at("sym:=").phase==Phase::PendingVerify,"pending");
    }
    require(engine.capsules().at("sym:=").phase==Phase::Done,pack);
    engine.advanceClock(86400000,1);
    require(verifies(nextSessionV3(engine,req)),"review due");
  }
  req.scope={KeyboardLayoutId::QwertyUs,"code","code_cpp",{}};
  req.mode=Mode::Test;
  TypingController::Clock::time_point now{};
  TypingController input([&]{return now;});
  auto g=generateV3(req);
  input.startNewSession(g,{});
  for(char c:g.text.substr(0,10)){
    input.handlePrintableKey(static_cast<unsigned char>(c));
    now+=std::chrono::milliseconds(150);
  }
  now+=std::chrono::seconds(60);
  require(input.checkTestTimeout(),"timed");
  auto rec=input.finalizeRecord();
  require(rec.units.size()==10 && rec.probePlan.size()==1,"trim untouched units");
  require(generateDrillV3(rec,MetricsEngine::computeSummary(rec)).drillWords.empty(),"no full text drill");
  std::vector<SessionRecord> batch(239,rec);
  int id=0;
  for(auto& s:batch)s.id=std::to_string(++id);
  const auto payload=BackupCodec::exportBackupJson(batch);
  InMemorySessionRepository repo;
  require(ImportService::importJson(repo,payload).insertedIds.size()==239,"239 restore");
  require(ImportService::importJson(repo,payload).identicalSkipped==239,"239 replay");
  rec.events[3].latMs=900;
  require(generateDrillV3(rec,MetricsEngine::computeSummary(rec)).drillWords.size()==1,"slow line");
  EngineV3 shift(req.scope);
  rec.text.clear();rec.events.clear();rec.units.clear();
  for(int j=0;j<200;++j){
    const char c="ab!c"[j%4];
    rec.text+=c;
    rec.events.push_back({j,c,static_cast<char32_t>(c),true,true,false,100.,c=='!'?800.:100.,100.*j,ShiftSide::L});
  }
  rec.pos=200;
  shift.append(rec);
  require(shift.impact().units.at("shift:L").savedSecPerK>0,"shift impact");
  GenerationV3 small;
  auto bank=parseWordlistPreview("alpha beta gamma delta").wordBankRecord;
  small.focus={"l"};
  auto practice=generateV3(small,bank);
  require(practice.text.find("alpha")!=std::string::npos,"small deck reachable");
  bank.entries={{R"({"w":"alpha"})"}};
  require(generateV3(small,bank).bankId.has_value(),"short alias");
  bank.entries={{R"({"text":"a🚀中"})"}};
  require(!generateV3(small,bank).bankId,"invalid bank fallback");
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

void waveA() {
  using namespace weakkey::v3;
  const auto domain=KeyDomain::forScope("code","code_cpp");
  require(codeKeyId(10)==10 && codeKeyId(126)==126 && !codeKeyId(127),"ASCII ids");
  require(domain.size()==96 && domain.indexOf('\n')==95,"96 printable and Enter");
  for(int i=0;i<96;++i) require(domain.indexOf(domain.scalarAt(i))==i,"key domain inverse");
  require(capabilities(Track::Code).usesShift && !capabilities(Track::Code).usesRuby &&
          defaultSchemeForTrack(Track::Code)==SchemeId::CodeSymbols,"code capabilities");
  require(classifyCodeError('{','[')=="shift_missed" && classifyCodeError('1','!')=="shift_extra" &&
          classifyCodeError('(',']')=="bracket_mismatch","code errors");
  auto layout=KeyboardLayoutId::QwertyUs;
  require(sameHandShift('{',ShiftSide::R,layout) && !sameHandShift('{',ShiftSide::L,layout) &&
          !sameHandShift('{',ShiftSide::Unknown,layout),"shift hand");
  GeneratedSession g;
  g.scope={layout,"code","code_symbols"};
  g.prepared=prepareCodeText("  A::b();\n\t  x != 1",true);
  g.text=g.prepared->targetKeys;
  require(g.text=="A::b();\nx != 1" && g.prepared->skippedIndent.size()==5,"verbatim code");
  g.parts.assign(g.text.size(),'t');
  TypingController input;
  input.startNewSession(g,{});
  for(auto c:g.text) require(input.handlePrintableKey(static_cast<unsigned char>(c),c=='A'?ShiftSide::L:ShiftSide::Unknown).correct,"code input");
  auto r=input.currentRecord();
  auto summary=MetricsEngine::computeSummary(r);
  require(summary.acc==1 && summary.codeErrors.at("same_hand_shift")==1,"shift does not penalize");
  EngineV3 engine(g.scope);
  require(engine.append(r),"code append");
  auto impact=engine.impact();
  for(auto k:{"sym::","cpair:::","cpair:!=","cpair:()","shift:L","shift:same_hand"})
    require(impact.units.at(k).hasSamples,k);
  require(!impact.units.contains("shift:R"),"unknown shift");
  SessionRecord slow;
  slow.track="code";slow.schemeId="code_symbols";
  for(int j=0;j<100;++j) slow.text+="foo->bar;";
  slow.pos=static_cast<int>(slow.text.size());
  for(int j=0;j<slow.pos;++j) {
    auto c=slow.text[static_cast<std::size_t>(j)];
    slow.events.push_back({j,c,static_cast<char32_t>(c),true,true,false,160,c=='>'?800.:160.,double(j)*160});
  }
  const auto scored=computeImpactV3(std::span(&slow,1),g.scope);
  const auto& pair=scored.units.at("cpair:->");
  EngineV3 measured(g.scope);
  double arrows=0,chars=0;
  for(const std::string_view line:codePack("code_symbols")) {
    chars+=static_cast<double>(line.size());
    for(auto at=line.find("->");at!=line.npos;at=line.find("->",at+1)) ++arrows;
  }
  measured.append(slow);
  // The pack decides how common a pair is, not this lopsided round.
  require(pair.savedSecPerK==unitExcess(pair)*measured.frequency("cpair:->") && std::abs(measured.frequency("cpair:->")-arrows/chars)<1e-12 &&
          selectFocusV3(scored,Mode::Bigram)==std::vector<std::string>{"cpair:->"},"measured pair impact");
  auto other=r;
  other.source="sandbox";other.bankHash="other";
  auto heat=heatmapV3(std::array{r,other},g.scope);
  require(heat.at(';').n==3 && heat.at('1').n==2,"physical keys and partition");
  AppSettings prefs;
  prefs.track="code";prefs.schemeId="code_symbols";
  prefs.manualFor(Mode::Letter)={"sym:{"};
  prefs.len=82;prefs.rememberTrack();
  prefs.track="en";prefs.restoreTrack();
  require(prefs.len==40 && prefs.manualLetter.empty(),"independent English defaults");
  prefs.track="code";prefs.restoreTrack();
  require(prefs.len==82,"restored code prefs");
  auto backup=BackupCodec::exportBackupJson({r,other},BackupPreferences::fromSettings(prefs));
  const auto i=backup.find("\"code\"");
  require(i!=backup.npos,"code in backup");
  auto trackAt=backup.find("\"track\"",backup.find("\"sessions\""));
  backup.replace(backup.find("\"code\"",trackAt),6,"\"future\"");
  auto restored=BackupCodec::parseBackupJson(backup);
  require(restored.ok() && restored.sessions.size()==1 && restored.unknownTracksSkipped==1,"skip unknown tracks");
  AppSettings applied;
  restored.preferences->applyTo(applied);
  require(applied.trackPrefs==prefs.trackPrefs && applied.manualFocusByScope==prefs.manualFocusByScope,"backup scoped preferences");
  r.events={{10,'!','1',false,true,false,0,{},0}};
  require(generateDrillV3(r,summary).text=="x != 1","drill code line");
  const std::vector<ZhWordEntry> words={{"中国","",{"zhong","guo"}},{"错","",{"bad!"}},{"北京","",{"bei","jing"}}};
  g.prepared=prepareText(words,"quanpin");
  require(g.prepared->skippedWords==1,"bad reading filtered");
  g.scope={KeyboardLayoutId::Dvorak,"zh-quanpin","quanpin","demo"};
  g.layout=g.scope.layout;g.mode=Mode::Test;g.bankId="local";
  g.parts.assign(g.prepared->targetKeys.size(),'p');
  TypingController::Clock::time_point now{};
  TypingController timed([&]{return now;});
  timed.startNewSession(g,{});
  timed.handlePrintableKey('x');
  for(auto c:g.prepared->targetKeys.substr(0,10)) {
    now+=std::chrono::milliseconds(100);
    timed.handlePrintableKey(static_cast<unsigned char>(c));
  }
  auto live=timed.liveMetrics();
  require(live.elapsedMs==1000 && live.speed==120 && live.completedUnits==2 && live.speedUnit==SpeedUnit::CpmHanzi,"partial live");
  now+=std::chrono::seconds(59);
  require(timed.checkTestTimeout(),"60s timeout");
  auto rec=timed.currentRecord();
  auto sum=MetricsEngine::computeSummary(rec);
  require(sum.speed==2 && sum.keysPerUnit==4.5 && sum.probeSpeed==2,"partial timed summary");
  auto drill=generateDrillV3(rec,sum);
  require(drill.scope==g.scope && drill.text=="zhongguo" && drill.prepared->displayText=="中国","drill metadata");
  require(extractZhErrorWords(std::span(&rec,1),"syl:zhong")==std::vector<std::string>{"中国"} &&
          extractZhErrorWords(std::span(&rec,1),"syl:guo").empty(),"first error only");
  GenerationV3 req;
  req.scope={layout,"zh-quanpin","quanpin"};
  WordBankRecord empty;
  empty.lang="zh";
  BankDataV3 data{empty,{},""};
  auto fallback=generateV3(req,&data);
  require(!fallback.warning.empty() && !fallback.text.empty(),"empty fallback");
  require(!EngineV3(req.scope).impact().units.at("dim:1").hasSamples,"unsampled");
  auto normal=generateV3(req);
  require(normal.prepared->units.size()>=38 && normal.prepared->units.size()<=42,"Hanzi budget");
  std::istringstream in(normal.prepared->displayText);
  std::map<std::string,int> counts;
  std::string last;
  for(std::string w;in>>w;) {require(w!=last && ++counts[w]<=2,"word cap");last=w;}
  req.mode=Mode::Test;req.focus={"x"};
  auto test=generateV3(req);
  req.seed=5; req.focus={"a"};
  require(test.focus.empty() && test.text!=generateV3(req).text && test.parts.find_first_not_of('p')==test.parts.npos,"fresh test text");
  req.seed=1;
  require(test.text==generateV3(req).text,"focus cannot steer a test");
  for(std::string key:{"dim:1","syl:zhong","final:;:ing","in_syllable:l;","cross_syllable:uy","sym:{","cpair:->","cpair:~!"}) {
    const bool code=key.starts_with("sym:") || key.starts_with("cpair:");
    const bool sp=key.starts_with("final:") || key.starts_with("in_syllable:") || key.starts_with("cross_syllable:");
    req.scope={layout,code?"code":sp?"zh-shuangpin":"zh-quanpin",code?"code_symbols":sp?"microsoft":"quanpin"};
    req.mode=key.starts_with("dim:")||key.starts_with("final:")||key.starts_with("sym:")?Mode::Letter:Mode::Bigram;
    ImpactV3 model; model.scope=req.scope;model.units[key].tier="train";
    req.impact=&model;req.cold=false;req.focus.clear();req.count=100;
    auto gen=generateV3(req);
    require(gen.focus==std::vector{key} && !gen.limitedCoverage && std::count(gen.highlightMask.begin(),gen.highlightMask.end(),true)>0,key.c_str());
    input.startNewSession(gen,{});
    for(auto c:gen.text) input.handlePrintableKey(static_cast<unsigned char>(c));
    TrainingEngineV3 training(req.scope);
    require(training.append(input.currentRecord()) && training.capsules().contains(key),"channel feedback");
  }
}

void waveOne() {
  auto row=[](std::string track,std::string scheme,std::string text){
    SessionRecord s;
    s.track=track;s.schemeId=scheme;s.text=text;s.mode=Mode::Letter;
    s.pos=static_cast<int>(text.size());
    s.parts.assign(text.size(),'t');
    for(int p=0;p<s.pos;++p) {
      const auto ch=static_cast<unsigned char>(text[static_cast<std::size_t>(p)]);
      s.events.push_back({p,static_cast<char>(ch),ch,true,true,false,p?100.:0.,p?std::optional(100.):std::nullopt,p*100.});
    }
    return s;
  };
  auto en=row("en","none","ab cd");
  en.events[3].dtMs=250;
  auto zh=row("zh-quanpin","quanpin","lv");
  zh.units={{R"({"word":0,"start":0,"length":2,"syllable":"lv"})"}};
  zh.displayText="绿";
  zh.events[1].ok=false;zh.events[1].typed='u';
  auto sp=row("zh-shuangpin","xiaohe","ni");
  auto alt=sp;alt.schemeId="abc";alt.source="sandbox";alt.bankHash="h";
  auto code=row("code","code_symbols","ab:#?!(1x");
  code.events[2].shift=ShiftSide::R;
  code.events[2].dtMs=400;
  code.events[3].shift=ShiftSide::L;
  for(std::size_t i=5;i<9;++i){code.events[i].ok=false;code.events[i].typed=U"1)!q"[i-5];}
  auto retry=code.events.back();retry.firstTry=false;code.events.push_back(retry);
  retry.isBackspace=true;code.events.push_back(retry);
  auto custom=zh;custom.mode=Mode::Custom;
  std::vector<SessionRecord> mixed{en,zh,sp,alt,code,custom};
  const auto b=computeTrackBaseStats(mixed);
  require(b.firstTryN==20 && b.firstTryErrors==5 && b.confusions.at({'v','u'})==1 &&
          b.latN==8 && b.latSum==1100 && b.meanKeyLatMs==137.5 && b.firstKeyExtraMs==112.5 &&
          b.symbolExtraMs==100 && b.phonetic.counts.at("yu_v")==1,"mixed base stats");
  require(b.shiftMissed==1 && b.shiftExtra==1 && b.bracketMismatch==1 && b.other==1 &&
          b.leftShift==1 && b.rightShift==1 && b.unknownShift==1 && b.sameHandShift==2 &&
          b.sameHandBySymbol.at('#')==1,"exclusive error vs posture");
  require(!computeTrackBaseStats(std::span(&zh,1)).meanKeyLatMs &&
          zhErrorCounts(mixed,"").at("绿")==1 && !MetricsEngine::computeSummary(code).hasProbe,
          "absent latency, custom exclusion, probe gap");
  TrainingEngineV3 eng(trainingScope(sp));
  for(const auto& s:mixed)eng.append(s);
  require(eng.metrics.health().regularSeq==1,"scheme and sandbox isolation");
  for(auto id:{"sym::","sym:#","sym:?"})require(computeUnitRoundStats(code,id).attempts==1,id);
  require(matchesWeaknessSubTab("zh-shuangpin",0,"i") && matchesWeaknessSubTab("zh-shuangpin",2,"cross_syllable:in") &&
          matchesWeaknessSubTab("zh-quanpin",0,"v") && matchesWeaknessSubTab("code",1,"cpair:::"),"tabs");
  TrainingEngineV3 qp(trainingScope(zh));
  zh.focus={"dim:29"};
  for(int i=0;i<2;++i) qp.append(zh);
  zh.events[1].ok=true;zh.events[1].typed='v';
  for(int i=0;i<2;++i) qp.append(zh);
  require(!qp.progress("dim:29"),"four looks are no trend");
  require(qp.metrics.impact().units.at("v").rawAttempts==4 && computeUnitRoundStats(zh,"v").latSum==100,"physical key");
  AppSettings prefs;
  const auto scope=trainingScope(code);
  prefs.manualFor(scope,Mode::Letter)={"y","sym:#","dim:7"};
  require(prefs.manualFor(scope,Mode::Letter)==std::vector<std::string>{"sym:#"},"reject invalid pins");
  GenerationV3 req;
  req.scope=scope;req.focus={"j","sym::"};
  require(generateV3(req).focus==std::vector<std::string>{"sym::"},"clean generation");
  ImpactV3 impact;impact.scope=scope;impact.units["sym::"].tier="train";
  std::map<std::string,FocusCapsuleVM> states;
  states["sym::"].phase=Phase::Done;
  require(selectFocusV3Filtered(impact,states,Mode::Letter).empty(),"exclude mastered pins");
}

int main() {
  try {
    waveOne();
    waveA();
    testV3();
    testV3Performance();
    sharedRounds();
    sharedCourse();
    codeLengthDefault();
    focusSlots();
    releaseCoverage();
    controls();
    isolation();
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}

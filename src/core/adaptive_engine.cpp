#include "core/keyboard_layout.hpp"
#include "core/pinyin_tables.hpp"
#include "core/adaptive_engine.hpp"

#include "core/metrics_engine.hpp"
#include "core/deterministic_math.hpp"
#include "core/word_bank.hpp"
#include "core/training_policy.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <optional>
#include <span>

// Keep intermediate products rounded as in ES2022.
#if defined(__clang__)
#pragma clang fp contract(off)
#elif defined(__GNUC__)
#pragma GCC optimize ("fp-contract=off")
#endif

namespace weakkey::core {
namespace {

struct FocusMetrics {
  double n;
  double nEff;
  double impact;
  double excess;
  std::optional<double> exLatSigned;
  double exErr;
};

std::optional<FocusMetrics> findFocus(Mode mode, const ImpactModel& impact, const std::string& key) {
  if (mode == Mode::Letter) {
    if (key.size() != 1) return std::nullopt;
    const auto it = impact.letters.find(key[0]);
    if (it == impact.letters.end()) return std::nullopt;
    const auto& x = it->second;
    return FocusMetrics{x.n, x.nEff, x.impact, x.excess, x.exLatSigned, x.exErr};
  }
  const auto it = impact.bigrams.find(key);
  if (it == impact.bigrams.end()) return std::nullopt;
  const auto& x = it->second;
  return FocusMetrics{x.n, x.nEff, x.impact, x.excess, x.exLatSigned, x.exErr};
}

int paceAsInt(double pace) {
  return static_cast<int>(std::clamp(std::round(pace), 0.0,
                                     static_cast<double>(std::numeric_limits<int>::max())));
}

} // namespace

std::vector<RankedImpact> AdaptiveEngine::rankImpact(Mode mode, const ImpactModel& impact) {
  if (mode == Mode::Custom || mode == Mode::Affix) return {};
  const auto& bank = WordBank::instance();
  std::vector<RankedImpact> ranked;
  const auto add = [&](std::string key, const auto& x) {
    if (!(x.nEff >= kMinEffectiveN && x.excess >= thresholdMs(impact.medIn) &&
          x.excessLow >= kMinExcessLowMs)) return;
    const bool extreme = impact.medIn > 0 &&
        (x.exLatSigned > impact.medIn || x.errS > std::max(0.12, 3 * x.catErr));
    ranked.push_back({key, x.impact, x.excess, x.n, x.impactLow, x.excessLow, extreme});
  };
  if (mode == Mode::Letter) {
    for (const auto& [key, item] : impact.letters) {
      if (isLowerLetter(key) && !bank.wordsForLetter(key).empty()) add(std::string(1, key), item);
    }
  } else {
    for (const auto& [key, item] : impact.bigrams) {
      if (!bank.wordsForBigram(key).empty()) add(key, item);
    }
  }
  std::stable_sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) {
    return a.impactLow != b.impactLow ? a.impactLow > b.impactLow : a.key < b.key;
  });
  return ranked;
}

std::map<std::string, FocusItemStatus> AdaptiveEngine::computeFocusStatus(
    Mode mode, const std::vector<SessionRecord>& sessions, const ImpactModel& currentImpact, HistoryCache* cache) {
  if (mode == Mode::Custom || mode == Mode::Affix) return {};
  HistoryCache local;
  if (!cache) cache = &local;
  std::vector<std::size_t> modeSessions;
  struct Run {
    std::size_t start = 0;
    std::size_t last = 0;
  };
  std::map<std::string, Run> runs;
  for (std::size_t i = 0; i < sessions.size(); ++i) {
    const auto& session = sessions[i];
    if (!cache->covers(session) || !trainingPolicy(session).contributesRotation || session.mode != mode) continue;
    const auto index = modeSessions.size();
    modeSessions.push_back(i);
    for (const auto& key : session.focus) {
      const auto [it, inserted] = runs.try_emplace(key, Run{index, index});
      auto& run = it->second;
      if (inserted || run.last == index) continue;
      if (index - run.last != 1) run.start = index;
      run.last = index;
    }
  }

  if (runs.empty()) return {};
  cache->sync(sessions);
  std::map<std::string, FocusItemStatus> result;
  for (const auto& [key, run] : runs) {
    const auto end = modeSessions[run.start];
    const auto base = cache->prefix(end);
    const auto start = findFocus(mode, *base, key);
    const int freshN = cache->freshAttempts(end, key);
    const auto current = findFocus(mode, currentImpact, key);
    auto& x = result[key];
    x.key = key;
    x.run = static_cast<int>(run.last - run.start + 1);
    x.since = static_cast<int>(modeSessions.size() - 1 - run.last);
    if (start) {
      x.startImpact = start->impact;
      x.startExcess = start->excess;
    }
    if (current) {
      x.impact = current->impact;
      x.excess = current->excess;
    }

    const bool wasWeak = start && start->excess > thresholdMs(base->medIn);
    if (!current || current->n < 4.0) {
      x.status = FocusState::Past;
    } else if (wasWeak && freshN >= 6 && current->nEff >= 4.0 &&
               ((start->impact > 0.0 && x.impact <= 0.4 * start->impact) ||
                x.excess <= thresholdMs(currentImpact.medIn))) {
      x.status = FocusState::Done;
    } else if (!wasWeak && x.since > 0) {
      x.status = FocusState::Past;
    } else if (x.run >= 4 && (!start || x.impact > 0.8 * start->impact || x.run >= 8) &&
               x.since < 4) {
      x.status = FocusState::Rest;
    } else {
      x.status = x.since == 0 ? FocusState::Active : FocusState::Past;
    }
    x.excluded = x.status == FocusState::Rest || (x.status == FocusState::Done && x.since < 6);
  }
  return result;
}

namespace {

struct Selection {
  std::vector<std::string> keys;
  std::string bottleneck;
};

Selection choose(Mode mode, const ImpactModel& impact, const std::map<std::string, FocusItemStatus>& statuses) {
  const auto limit = mode == Mode::Letter ? 3U : 4U;
  Selection result;
  double best = 0;
  for (const auto& item : AdaptiveEngine::rankImpact(mode, impact)) {
    const auto it = statuses.find(item.key);
    if (it != statuses.end() && it->second.excluded) continue;
    if (result.keys.size() < limit) {
      result.keys.push_back(item.key);
    } else if (item.extreme && item.excessLow > best) {
      best = item.excessLow;
      result.bottleneck = item.key;
    }
  }
  if (!result.bottleneck.empty()) result.keys.back() = result.bottleneck;
  return result;
}

} // namespace

std::vector<std::string> AdaptiveEngine::selectAutoFocus(
    Mode mode, const std::vector<SessionRecord>& sessions, const ImpactModel& currentImpact, HistoryCache* cache) {
  return choose(mode, currentImpact, computeFocusStatus(mode, sessions, currentImpact, cache)).keys;
}

std::map<std::string, FocusExplanation> AdaptiveEngine::explainFocus(
    Mode mode, const std::vector<std::string>& focus, bool manual,
    const std::vector<SessionRecord>& sessions, const ImpactModel& currentImpact, HistoryCache* cache, bool drill) {
  const auto statuses = computeFocusStatus(mode, sessions, currentImpact, cache);
  std::map<std::string, FocusExplanation> result;
  if (mode == Mode::Custom || mode == Mode::Affix) return result;
  const auto bottleneck = manual || drill ? std::string{} : choose(mode, currentImpact, statuses).bottleneck;
  for (const auto& key : focus) {
    auto& explanation = result[key];
    explanation.manual = manual;
    explanation.bottleneck = !bottleneck.empty() && key == bottleneck;
    if (const auto item = findFocus(mode, currentImpact, key); item && item->n >= 1) {
      explanation.latencyDeltaMs = item->exLatSigned;
      explanation.errorCostMs = item->exErr;
      explanation.secondsPerThousandWords = std::isfinite(item->impact) ? item->impact / 1000.0 : 0;
    }
    const auto it = statuses.find(key);
    if (it != statuses.end() && it->second.since == 0) explanation.consecutiveSessions = it->second.run;
  }
  return result;
}

int AdaptiveEngine::computeAutoPace(
    Mode mode, const AppSettings& settings, const std::vector<SessionRecord>& sessions,
    const std::unordered_map<std::string, SessionSummary>& summaries) {
  if (settings.paceLock && *settings.paceLock != 0) return *settings.paceLock;
  struct Sample {
    const SessionRecord& record;
    const SessionSummary& summary;
  };
  std::vector<Sample> all, same, paced;
  for (const auto& session : sessions) {
    const auto it = summaries.find(session.id);
    const bool inScope=settings.track=="en" && settings.activeBankId.empty()?
      isEnBaselineSession(session) && session.layout==settings.layout:
      session.track==settings.track && session.schemeId==settings.schemeId && session.layout==settings.layout &&
      (settings.activeBankHash.empty() || session.bankHash==settings.activeBankHash) &&
      (session.source=="sandbox"?session.bankId==settings.activeBankId:settings.activeBankId.empty() || session.bankId==settings.activeBankId);
    if (!inScope || !trainingPolicy(session).contributesPace || it == summaries.end()) continue;
    const Sample sample{session, it->second};
    all.push_back(sample);
    if (session.mode != mode) continue;
    same.push_back(sample);
    if (session.pace) paced.push_back(sample);
  }
  const auto& pool = same.size() >= 2 ? same : all;
  std::vector<double> speeds;
  for (std::size_t i = pool.size() > 5 ? pool.size() - 5 : 0; i < pool.size(); ++i) {
    const double speed = pool[i].summary.wpm;
    if (speed > 0.0 && std::isfinite(speed)) speeds.push_back(speed);
  }
  std::sort(speeds.begin(), speeds.end());
  const double base = speeds.empty() ? 40.0 : speeds[speeds.size() / 2];
  const int lower = std::max(15, paceAsInt(base * 0.92));
  const int upper = std::max(lower, paceAsInt(base * 1.18));
  int candidate = paceAsInt(base * 1.03);
  if (!paced.empty()) {
    const auto& last = paced.back();
    const double previous = *last.record.pace;
    const int target = settings.targetAcc * 10;
    if (accTenths(last.summary.acc) < target) {
      candidate = paceAsInt(previous * 0.95);
    } else if (previous < paceAsInt(base) && last.summary.wpm >= base) {
      candidate = paceAsInt(base);
    } else {
      const auto recent = [&](std::size_t n, const auto& good) {
        return paced.size() >= n && std::all_of(paced.end() - static_cast<std::ptrdiff_t>(n), paced.end(), good);
      };
      const auto kept = [&](std::size_t n, int margin) {
        return recent(n, [&](const Sample& sample) {
          return std::abs(*sample.record.pace - previous) < 0.5 && accTenths(sample.summary.acc) >= target + margin;
        });
      };
      // Two rounds clearly above the target raise the pace. Just meeting it takes four, and then one step.
      candidate = paceAsInt(kept(2, 10) ? std::max(previous + 2.0, previous * 1.05)
          : kept(4, 0) && recent(4, [&](const Sample& sample) { return sample.summary.wpm >= previous; }) ? previous + 1
                                                                                                         : previous);
    }
  }
  return std::clamp(candidate, lower, upper);
}

} // namespace weakkey::core

namespace weakkey::core {
namespace {
// How much practice counts as evidence. A unit passes on its last 36 appearances, then on six held-out ones.
constexpr std::size_t kWindow=36,kMinWindow=20,kChecks=6;
constexpr int kProgressMin=48;
// Even with its allowance no finger may be more than 16% slower than similar movements: ln(1.16) is .15.
constexpr double kPassLog=.1,kEaseMax=.05,kCheckLog=.15;
// `clean` is the usual chance of typing a unit without a slip. `fair` is the same with a limit per key:
// careless typing is no excuse.
constexpr double kSlipMax=.055;
int checksPerWord(int available) {return available>=3?2:available==2?3:static_cast<int>(kChecks);}
// Little fingers, ring fingers and rows away from home may stay a little slower.
double easeOf(char ch,KeyboardLayoutId layout) {
  const auto at=KeyboardLayout::position(static_cast<unsigned char>(ch),layout);
  if(!at || !at->finger) return 0;
  const auto f=*at->finger;
  const double finger=f==Finger::LeftPinky || f==Finger::RightPinky?.08:f==Finger::LeftRing || f==Finger::RightRing?.04:0;
  return std::min(kEaseMax,finger+(at->row==2?0:.04));
}
void addKey(FocusLook& look,const Observation& o,bool wrong,double ease) {
  look.clean*=1-o.rate;
  look.fair*=1-std::min(kSlipMax,o.rate);
  if(wrong) look.wrong=1;
  if(o.start) look.start=true;
  if(o.y>0) {
    ++look.n;
    look.log+=o.y-o.mu;
    look.ease+=ease;
    look.mu+=o.mu;
  }
}
struct Tally {int count=0,timed=0,wrong=0; double log=0,eased=0,mu=0,rate=0,fair=0;};
Tally tally(const std::vector<FocusLook>& looks,bool inside=false) {
  Tally t;
  for(const auto& l:looks) {
    if(inside && l.start) continue;
    ++t.count;
    t.wrong+=l.wrong;
    t.rate+=1-l.clean;
    t.fair+=1-l.fair;
    if(!l.n) continue;
    ++t.timed;
    t.log+=l.log/l.n;
    t.eased+=(l.log-l.ease)/l.n;
    t.mu+=l.mu/l.n;
  }
  return t;
}
// Slips up to one and a half times the usual rate are normal, and one slip always is. The pause before a word
// hides how slow its first key is, so later keys decide when there are enough.
bool passes(const std::vector<FocusLook>& looks,int minTimed,auto speed) {
  const auto all=tally(looks),inside=tally(looks,true);
  const auto& t=inside.timed>=minTimed?inside:all;
  return all.wrong<=std::max(1.,std::floor(all.fair*1.5+.5)) && t.timed>=minTimed && speed(t);
}
// The window is looked at after every round, so half a standard error keeps a slow key from passing by luck.
bool trained(const Tally& t) {return t.eased/t.timed+.15/std::sqrt(static_cast<double>(t.timed))<=kPassLog;}
// At the check the latest window only has to agree.
bool steady(const Tally& t) {return t.eased/t.timed<=kPassLog;}
bool verified(const Tally& t) {return t.log/t.timed<=kCheckLog;}
double excessOf(const std::vector<FocusLook>& looks,double errCost) {
  const auto t=tally(looks);
  return (t.timed?v3::expBounded(t.mu/t.timed)*std::max(0.,v3::expm1Bounded(t.log/(t.timed+kLatSmoothingK))):0)+
      std::max(0.,(t.wrong-t.rate)/(t.count+kErrSmoothingK))*errCost;
}
bool learning(Phase p) {return p==Phase::Active || p==Phase::Relapsed;}
}
int checksLeft(const FocusCapsuleVM& state) {return static_cast<int>(kChecks)-static_cast<int>(state.checks.size());}
bool checkReady(const FocusCapsuleVM& state,const ScopeHealthVM* health,int ahead) {
  return !state.flags.resting && (state.phase==Phase::ReviewDue || (state.phase==Phase::PendingVerify &&
      (!health || health->maxObservedDay>state.pendingDay || health->regularSeq+ahead>=state.pendingRound+3)));
}
FocusCapsuleVM reduceFocus(FocusCapsuleVM s, const FocusEvidence& e) {
  s.maxObservedTsMs = std::max(s.maxObservedTsMs,e.tsMs);
  const int day = s.maxObservedDay = std::max(s.maxObservedDay,e.currentDay);
  if (s.phase == Phase::Done && day >= s.dueDay) s.phase = Phase::ReviewDue;
  if (e.verdict==Verdict::None || s.phase == Phase::Done) return s;
  if (learning(s.phase)) {
    if (e.verdict==Verdict::Ready) {
      s.phase=Phase::PendingVerify;
      s.pendingDay=day;
      s.pendingRound=e.regularSeq;
      s.flags.resting=false;
    }
  } else if (e.verdict==Verdict::Pass) {
    constexpr int intervals[]={1,3,7,21};
    s.dueDay=day+intervals[s.stage];
    s.stage=std::min(3,s.stage+1);
    s.phase=Phase::Done;
  } else if (e.verdict==Verdict::Fail) {
    s.phase=s.phase==Phase::ReviewDue ? Phase::Relapsed : Phase::Active;
    s.stage=0;
  }
  s.words.clear();
  s.checks.clear();
  return s;
}
bool isCodeSymbolChar(char c) {
  const auto u = static_cast<unsigned char>(c);
  return u > 32 && u <= 126 && !std::isalnum(u);
}
bool validFocus(std::string_view track,Mode mode,std::string_view k) {
  if(mode!=Mode::Letter && mode!=Mode::Bigram) return false;
  bool single=mode==Mode::Letter;
  if(track=="code") {
    if(single) return k.starts_with("sym:") && k.size()==5 && (isCodeSymbolChar(k[4]) || (k[4]>='0' && k[4]<='9'));
    return k.starts_with("cpair:") && k.size()==8 && isCodeSymbolChar(k[6]) && isCodeSymbolChar(k[7]);
  }
  if(track=="keys") return single && k.size()==1 && isLowerLetter(k[0]);
  if(track=="en") return k.size()==(single?1u:2u) && std::all_of(k.begin(),k.end(),isLowerLetter);
  if(single && k.size()==1) return (track=="zh-quanpin" || track=="zh-shuangpin") &&
      (isLowerLetter(k[0]) || (track=="zh-shuangpin" && k==";"));
  if(track=="zh-quanpin") return single?k.starts_with("dim:"):k.starts_with("syl:");
  return track=="zh-shuangpin" && (single?k.starts_with("final:"):k.starts_with("in_syllable:")||k.starts_with("cross_syllable:"));
}
std::vector<std::string> selectFocusV3(const ImpactV3& impact, Mode mode) {
  return selectFocusV3Filtered(impact,{},mode);
}
// "Key h" and "Initial h" are one keystroke. Automatic focus should not spend two slots on it.
static char focusKeyOf(std::string_view track,std::string_view k) {
  if(k.size()==1) return k.front();
  if(track=="zh-quanpin" && k.starts_with("dim:")) {
    const auto id=static_cast<std::size_t>(std::stoi(std::string(k.substr(4))));
    const auto zero=v3::kInitials23.size();
    if(id==zero || id>zero+v3::kFinals34.size()) return 0;
    const auto name=id<zero?v3::kInitials23[id]:v3::kFinals34[id-zero-1];
    return name.size()==1?name.front():'\0';
  }
  return track=="zh-shuangpin" && k.starts_with("final:") && k.size()>6?k[6]:'\0';
}
std::vector<std::string> selectFocusV3Filtered(const ImpactV3& impact,
    const std::map<std::string,FocusCapsuleVM>& states,Mode mode) {
  std::vector<std::string> keys;
  const bool letter=mode==Mode::Letter;
  for (const auto& [k,u]:impact.units)
    if (validFocus(impact.scope.track,mode,k) && u.tier=="train") {
      auto it=states.find(k);
      if(it==states.end() || (!it->second.flags.resting &&
          (it->second.phase==Phase::Active || it->second.phase==Phase::Relapsed))) keys.push_back(k);
    }
  std::sort(keys.begin(),keys.end(),[&](auto& a,auto& b){
    return impactBefore(impact.units.at(a),a,impact.units.at(b),b);
  });
  std::string seen;
  std::erase_if(keys,[&](const auto& k){
    const char key=focusKeyOf(impact.scope.track,k);
    if(!key) return false;
    if(seen.find(key)!=seen.npos) return true;
    seen+=key;
    return false;
  });
  const std::size_t cap=letter?3:4;
  if (keys.size()>cap) {
    auto it=std::max_element(keys.begin()+static_cast<int>(cap)-1,keys.end(),[&](auto& a,auto& b){
      return impact.units.at(a).latencyDeltaMs<impact.units.at(b).latencyDeltaMs;
    });
    if (impact.units.at(*it).latencyDeltaMs>=2*thresholdMs(impact.health.medIn)) keys[cap-1]=*it;
    keys.resize(cap);
  }
  return keys;
}
}

namespace weakkey::core {
void TrainingEngineV3::advanceClock(std::int64_t tsMs,int day) {
  metrics.advanceClock(tsMs,day);
  for (auto& [key,state]:states_) {
    FocusEvidence e;
    e.currentDay=metrics.health().maxObservedDay;
    e.tsMs=metrics.health().maxObservedTsMs;
    state=reduceFocus(state,e);
  }
}

std::optional<FocusProgress> TrainingEngineV3::progress(const std::string& key) const {
  const auto it=runs_.find(key);
  if(it==runs_.end() || it->second.seen<kProgressMin || it->second.recent.size()<kMinWindow) return std::nullopt;
  const double cost=metrics.errorCost();
  return FocusProgress{excessOf(it->second.first,cost),excessOf(it->second.recent,cost)};
}

bool TrainingEngineV3::append(const SessionRecord& s) {
  if (!metrics.append(s)) return false;
  const auto& h=metrics.health();
  const auto layout=metrics.scope().layout;
  advanceClock(h.maxObservedTsMs,h.maxObservedDay);
  if (s.drill || (s.mode!=Mode::Letter && s.mode!=Mode::Bigram)) return true;
  std::vector<std::string> focus;
  for (const auto& key:s.focus) if (validFocus(s.track,s.mode,key)) {
    focus.push_back(key);
    states_.try_emplace(key);
  }
  if (states_.empty()) return true;
  struct Open {int p=-2,unit=-1; std::size_t look=0;};
  std::map<std::string,std::vector<FocusLook>> looks;
  std::map<std::string,std::vector<std::pair<std::string,FocusLook>>> held;
  std::map<std::string,Open> open;
  std::size_t plan=0;
  ProbeRange probe;
  if(!s.probePlan.empty()) probe=decodeProbe(s.probePlan.front());
  for(const auto& o:metrics.lastRound()) {
    while(plan<s.probePlan.size() && probe.end<=o.p)
      if(++plan<s.probePlan.size()) probe=decodeProbe(s.probePlan[plan]);
    const bool check=plan<s.probePlan.size() && probe.held && o.p>=probe.start;
    for(const auto& key:o.ids) {
      if(!states_.contains(key)) continue;
      const bool wrong=key.size()>2?o.wrong:o.error;
      const double ease=easeOf(o.t,layout);
      auto& mine=looks[key];
      auto& last=open[key];
      // Only units of several keys can continue from one key to the next.
      if(mine.empty() || key.size()<=2 || o.unit<0 || last.unit!=o.unit || last.p!=o.p-1) {
        mine.emplace_back();
        last.look=mine.size()-1;
      }
      addKey(mine[last.look],o,wrong,ease);
      last.p=o.p;
      last.unit=o.unit;
      // A held-out line can check every due unit it contains, not only the one it was picked for.
      if(!check) continue;
      auto word=s.text.substr(static_cast<std::size_t>(probe.start),static_cast<std::size_t>(probe.end-probe.start));
      auto& words=held[key];
      auto it=std::find_if(words.begin(),words.end(),[&](const auto& w){return w.first==word;});
      if(it==words.end()) {
        FocusLook look;
        look.round=h.regularSeq;
        look.available=probe.key.empty() || probe.key==key?probe.available:3;
        it=words.insert(words.end(),{std::move(word),look});
      }
      addKey(it->second,o,wrong,ease);
    }
  }
  const double rateCost=metrics.errorCost()/metrics.medianLatency();
  for (auto& [key,state] : states_) {
    auto& run = runs_[key];
    const auto& mine=looks[key];
    const bool focused=std::find(focus.begin(),focus.end(),key)!=focus.end();
    if(focused && !run.rounds) {
      run.seen=0;
      run.first.clear();
    }
    run.seen+=static_cast<int>(mine.size());
    for(const auto& look:mine) {
      if(run.first.size()<kWindow) run.first.push_back(look);
      run.recent.push_back(look);
    }
    if(run.recent.size()>kWindow) run.recent.erase(run.recent.begin(),run.recent.end()-static_cast<std::ptrdiff_t>(kWindow));
    auto verdict=Verdict::None;
    if(learning(state.phase)) {
      if(!mine.empty() && run.recent.size()>=kMinWindow && passes(run.recent,15,trained)) verdict=Verdict::Ready;
    } else if(held.contains(key) && checkReady(state,&h)) {
      for(const auto& [word,look]:held.at(key)) {
        state.flags.limitedCoverage=look.available<3;
        // An untimed key says nothing about speed, and a familiar word must not fill the whole test.
        const auto seen=state.words.find(word);
        if((!look.n && !look.wrong) || (seen!=state.words.end() && seen->second>=checksPerWord(look.available))) continue;
        // Six checks decide, together with the latest window: six presses alone let too many slow keys pass.
        // The last check waits for another round.
        if(state.checks.size()>=kChecks || (state.checks.size()==kChecks-1 && state.checks.front().round==look.round)) break;
        ++state.words[word];
        state.checks.push_back(look);
      }
      if(state.checks.size()>=kChecks)
        verdict=passes(state.checks,static_cast<int>(kChecks)-1,verified) && passes(run.recent,15,steady)?Verdict::Pass:Verdict::Fail;
    }
    if(verdict!=Verdict::None) {
      state=reduceFocus(state,{h.maxObservedDay,h.regularSeq,h.maxObservedTsMs,verdict});
      // A failed check needs new evidence before the next one.
      if(verdict==Verdict::Fail) run.recent.clear();
    }
    if (!focused) {
      run.rounds = run.stalled = 0;
      run.best.reset();
      if (++run.away >= 4) state.flags.resting = false;
      continue;
    }
    run.away = 0;
    ++run.rounds;
    ++run.stalled;
    if (!mine.empty() && !run.recent.empty()) {
      const auto t=tally(run.recent);
      const double score=(t.timed?t.log/t.timed:0)+static_cast<double>(t.wrong)/t.count*rateCost;
      if(!run.best || score<*run.best-.02) {
        if(run.best) run.stalled=0;
        run.best=score;
      }
    }
    if (learning(state.phase) && (run.rounds >= 8 || run.stalled >= 4)) state.flags.resting = true;
  }
  return true;
}
}

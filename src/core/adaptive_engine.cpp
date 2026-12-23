#include "core/keyboard_layout.hpp"
#include "core/pinyin_tables.hpp"
#include "core/adaptive_engine.hpp"

#include "core/metrics_engine.hpp"
#include "core/word_bank.hpp"
#include "core/training_policy.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <optional>
#include <span>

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
    if (!isEnBaselineSession(session) || !trainingPolicy(session).contributesRotation || session.mode != mode) continue;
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
    const bool inScope=settings.track=="en" && settings.activeBankId.empty()?isEnBaselineSession(session):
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
      const auto strong = [&](const Sample& sample) {
        return std::abs(*sample.record.pace - previous) < 0.5 && accTenths(sample.summary.acc) >= target + 10;
      };
      candidate = paced.size() >= 2 && strong(last) && strong(paced[paced.size() - 2])
          ? paceAsInt(std::max(previous + 2.0, previous * 1.05)) : paceAsInt(previous);
    }
  }
  return std::clamp(candidate, lower, upper);
}

} // namespace weakkey::core

namespace weakkey::core {
FocusCapsuleVM reduceFocus(FocusCapsuleVM s, const FocusEvidence& e) {
  s.maxObservedTsMs = std::max(s.maxObservedTsMs,e.tsMs);
  int day = s.maxObservedDay = std::max(s.maxObservedDay,e.currentDay);
  if (s.phase == Phase::Done && day >= s.dueDay) s.phase = Phase::ReviewDue;
  if (e.attempts <= 0 || s.flags.resting || s.phase == Phase::Done) return s;
  if (s.phase == Phase::Active || s.phase == Phase::Relapsed) {
    if (e.ready && e.speedPassed) {
      s.phase=Phase::PendingVerify;
      s.pendingDay=day;
      s.pendingRound=e.regularSeq;
      s.words.clear();
      s.slipRetries=s.errors=0;
    }
    return s;
  }
  if (day <= s.pendingDay && e.regularSeq < s.pendingRound+3) return s;
  s.flags.limitedCoverage=e.availableWords<3;
  for (auto& word:e.holdout) if (s.words[word]<2) ++s.words[word];
  s.errors+=e.errors;
  if (e.errors==1 && e.attempts>=4 && e.isolatedError && e.speedPassed && !s.slipRetries) {
    ++s.slipRetries;
    return s;
  }
  int n=0;
  for (auto& item:s.words) n+=item.second;
  if (n<2*std::max(2,std::min(3,e.availableWords)) || e.holdout.empty()) return s;
  if (!e.speedPassed || s.errors>s.slipRetries) {
    s.phase=s.phase==Phase::ReviewDue ? Phase::Relapsed : Phase::Active;
    s.stage=0;
  } else {
    constexpr int intervals[]={1,3,7,21};
    s.dueDay=day+intervals[s.stage];
    s.stage=std::min(3,s.stage+1);
    s.phase=Phase::Done;
  }
  s.words.clear();
  s.errors=s.slipRetries=0;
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
    if(single) return k.starts_with("sym:") && k.size()==5 && isCodeSymbolChar(k[4]);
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

bool TrainingEngineV3::append(const SessionRecord& s) {
  if(!trainingPolicy(s).contributesImpact || trainingScope(s)!=metrics.scope()) return false;
  std::optional<ImpactV3> prior;
  if(!s.drill) for(const auto& key:s.focus) {
    if(!validFocus(s.track,s.mode,key) || (runs_.contains(key) && runs_.at(key).rounds)) continue;
    if(!prior) prior=metrics.impact();
    auto it=prior->units.find(key);
    if(it!=prior->units.end() && it->second.hasSamples)
      startExcess[key]=std::max(0.,it->second.latencyDeltaMs)+it->second.errorCostMs;
    else startExcess.erase(key);
  }
  if (!metrics.append(s)) return false;
  const auto& h=metrics.health();
  advanceClock(h.maxObservedTsMs,h.maxObservedDay);
  if (s.drill || (s.mode!=Mode::Letter && s.mode!=Mode::Bigram)) return true;
  for (auto& key:s.focus) if (validFocus(s.track,s.mode,key)) states_.try_emplace(key);
  if (states_.empty()) return true;
  const auto median=metrics.medianLatency();
  // Track all focused attempts independently of holdout-only verification.
  struct RoundStats { int attempts = 0, errors = 0, timed = 0; double sum = 0; };
  std::map<std::string,RoundStats> focused;
  for (const auto& key : s.focus) if (states_.contains(key)) focused.try_emplace(key);
  std::map<std::string,FocusEvidence> samples;
  std::map<std::string,std::pair<double,int>> speeds;
  const auto channels=sessionChannels(s);
  std::size_t plan=0;
  ProbeRange probe;
  if(!s.probePlan.empty()) probe=decodeProbe(s.probePlan.front());
  int dirty=-2;
  for (auto& ev:s.events) {
    if (ev.isBackspace || !ev.firstTry || ev.pos<0 || static_cast<std::size_t>(ev.pos)>=s.text.size()) continue;
    const auto p=static_cast<std::size_t>(ev.pos);
    while(plan<s.probePlan.size() && probe.end<=ev.pos) {
      if(++plan<s.probePlan.size()) probe=decodeProbe(s.probePlan[plan]);
    }
    const bool held=plan<s.probePlan.size() && probe.held && ev.pos>=probe.start;
    for (auto& key:channels[p]) {
      auto it=states_.find(key);
      if (it==states_.end()) continue;
      const auto phase=it->second.phase;
      const bool verifying=phase==Phase::PendingVerify || phase==Phase::ReviewDue;
      const bool timed = ev.ok && dirty != ev.pos-1 && ev.latMs.value_or(0) > 0;
      const double latency = timed ? std::clamp(*ev.latMs,20.,2000.) : 0;
      auto focus = focused.find(key);
      if (focus != focused.end()) {
        auto& stats = focus->second;
        ++stats.attempts;
        stats.errors += !ev.ok;
        stats.timed += timed;
        stats.sum += latency;
      }
      if (verifying ? (!held || (!probe.key.empty() && probe.key!=key)) : focus == focused.end()) continue;
      auto& e=samples[key];
      ++e.attempts;
      if (!ev.ok) ++e.errors;
      if (held) {
        e.availableWords=probe.available;
        e.holdout.push_back(s.text.substr(static_cast<std::size_t>(probe.start),static_cast<std::size_t>(probe.end-probe.start)));
      }
      if (timed) {
        auto& speed=speeds[key];
        speed.first+=latency;
        ++speed.second;
      }
    }
    if (!ev.ok) dirty=ev.pos;
  }
  for (auto& [key,e]:samples) {
    auto [sum,n]=speeds[key];
    e.currentDay=h.maxObservedDay;
    e.tsMs=h.maxObservedTsMs;
    e.regularSeq=h.regularSeq;
    e.ready=e.attempts>=4 && !e.errors;
    e.isolatedError=e.errors==1;
    e.speedPassed=n>0 && sum/n<=median+thresholdMs(median);
    states_[key]=reduceFocus(states_[key],e);
  }
  for (auto& [key,state] : states_) {
    auto& run = runs_[key];
    auto it = focused.find(key);
    if (it == focused.end()) {
      run.rounds = run.stalled = 0;
      run.errorRate = -1;
      if (++run.away >= 4) state.flags.resting = false;
      continue;
    }
    run.away = 0;
    ++run.rounds;
    ++run.stalled;
    const auto& stats = it->second;
    if (stats.attempts) {
      const double rate = double(stats.errors) / stats.attempts;
      const double latency = stats.timed ? stats.sum / stats.timed : 0;
      if (run.errorRate < 0 || rate < run.errorRate ||
          (rate == run.errorRate && latency > 0 && (run.latency == 0 || latency < run.latency))) {
        if (run.errorRate >= 0) run.stalled = 0;
        run.errorRate = rate;
        run.latency = latency;
      }
    }
    if (run.rounds >= 8 || run.stalled >= 4) state.flags.resting = true;
  }
  return true;
}
}

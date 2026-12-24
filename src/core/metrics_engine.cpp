#include "core/metrics_engine.hpp"

#include "core/zh_error_classifier.hpp"
#include "core/deterministic_math.hpp"
#include "storage/mini_json.hpp"
#include <limits>
#include <sstream>
#include "core/word_bank.hpp"
#include "core/training_policy.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numeric>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

// Keep intermediate products rounded as in ES2022.
#if defined(__clang__)
#pragma clang fp contract(off)
#elif defined(__GNUC__)
#pragma GCC optimize ("fp-contract=off")
#endif

namespace weakkey::core {
namespace {

using Category = BigramCategory;
constexpr std::array kCategories{Category::SameKey, Category::SameFinger,
                                 Category::SameHand, Category::Alternate};
constexpr std::array kCategoryRatio{0.86, 1.36, 1.12, 0.92};

char charAt(std::string_view text, int pos) {
  const auto index = static_cast<std::size_t>(pos);
  return index < text.size() ? text[index] : '\0';
}

double meanOf(const std::vector<double>& values) {
  return values.empty() ? 0.0 : std::accumulate(values.begin(), values.end(), 0.0) / static_cast<double>(values.size());
}

double activeWpm(int count, double milliseconds) {
  if (!(count > 0 && milliseconds > 0.0)) return 0.0;
  const double minutes = milliseconds / 60000.0;
  if (minutes == 0.0) return 0.0;
  const double wpm = (count / 5.0) / minutes;
  return std::isfinite(wpm) ? wpm : 0.0;
}

struct FirstTryPositions {
  std::unordered_set<int> seen;
  std::unordered_set<int> swapped;

  explicit FirstTryPositions(const SessionRecord& record) {
    for (const auto& event : record.events) {
      if (!event.isBackspace && event.firstTry) seen.insert(event.pos);
    }
  }

  bool registerSwap(int pos) {
    swapped.insert(pos);
    return !seen.contains(pos + 1);
  }

  bool incomingAlreadyCharged(int pos) const { return swapped.contains(pos - 1); }
};

constexpr auto maxKeys = v3::KeyDomain::shuangpin27();
auto domainOf(const SessionRecord& s) { return v3::KeyDomain::forScope(s.track,s.schemeId); }

using Json = storage::json::Value;
int indexOf(const Json& obj,std::string_view name) {
  const auto* v=obj.find(name);
  if(!v || !v->isNumber()) return -1;
  const double n=v->number();
  return n>=0 && n<=std::numeric_limits<int>::max() && std::trunc(n)==n?static_cast<int>(n):-1;
}
PreparedUnit decodeUnit(const TextUnit& u) {
  const auto obj=storage::json::parse(u.json,{},true);
  const int start=indexOf(obj,"start");
  const int end=indexOf(obj,"end");
  if(start<0)return {-1,0,-1,{}};
  const int len=obj.find("length")?indexOf(obj,"length"):end>=start?end-start:0;
  if(len<=0 || len>std::numeric_limits<int>::max()-start)return {-1,0,-1,{}};
  const auto* s=obj.find("syllable");
  return {start,len,indexOf(obj,"word"),s && s->string()?*s->string():std::string{}};
}
ErrorDiagnosis diagnosis(const SessionRecord& s,const KeystrokeEvent& e,const PreparedUnit* unit=nullptr,
                          std::string_view previous={}) {
  ZhErrorContext ctx{s.text,e.pos,e.typed,s.layout,v3::parseSchemeId(s.schemeId).value_or(v3::SchemeId::None)};
  PreparedUnit found;
  std::string prev;
  if (!unit && v3::capabilities(s.track).isChinese) for (const auto& raw:s.units) {
    found=decodeUnit(raw);
    if (found.start>=0 && e.pos>=found.start && e.pos-found.start<found.length) {
      unit=&found;
      previous=prev;
      break;
    }
    prev=found.syllable;
  }
  if (unit) {
    ctx.syllable=unit->syllable;
    ctx.unitStart=unit->start;
    ctx.unitLength=unit->length;
    ctx.prevSyllable=previous;
  }
  return classifyZhError(ctx);
}
bool outgoing(const SessionRecord& s,const KeystrokeEvent& e,char next) {
  return !e.ok && shouldCountAsSwap(diagnosis(s,e),domainOf(s).pairIndex(char(e.target),next)>=0);
}

} // namespace

void HistoryCache::clear() {
  summaries_.clear();
  ids_.clear();
  features_.clear();
  prefixes_.clear();
}

void HistoryCache::setLayout(KeyboardLayoutId layout) {
  if (layout_ == layout) return;
  layout_ = layout;
  clear();
}

bool HistoryCache::covers(const SessionRecord& session) const {
  return isEnBaselineSession(session) && trainingPolicy(session).contributesImpact &&
         (!layout_ || session.layout == *layout_);
}

void HistoryCache::sync(std::span<const SessionRecord> sessions) {
  std::size_t common = 0;
  while (common < ids_.size() && common < sessions.size() && ids_[common] == sessions[common].id &&
         features_[common].adaptive == covers(sessions[common]) &&
         features_[common].eventCount == sessions[common].events.size()) ++common;
  if (common == ids_.size() && common == sessions.size()) return;
  prefixes_.erase(prefixes_.upper_bound(common), prefixes_.end());
  if (common < ids_.size()) {
    for (std::size_t i = common; i < ids_.size(); ++i) summaries_.erase(ids_[i]);
  }
  ids_.resize(common);
  features_.resize(common);
  for (const auto& session : sessions.subspan(common)) {
    if (!summaries_.contains(session.id)) summaries_.emplace(session.id, MetricsEngine::computeSummary(session));
    features_.push_back(covers(session) ? extract(session) : Features{});
    features_.back().eventCount = session.events.size();
    ids_.push_back(session.id);
  }
}

bool MetricsEngine::isInWordTransition(char previous, char target) {
  return isLowerLetter(previous) && isLowerLetter(target);
}

bool MetricsEngine::isInWordTransition(std::string_view text, int pos) {
  return pos > 0 && isInWordTransition(charAt(text, pos - 1), charAt(text, pos));
}

bool MetricsEngine::isInWordTransition(const SessionRecord& session, const KeystrokeEvent& event) {
  return event.pos > 0 && static_cast<std::size_t>(event.pos) < session.text.size() &&
         domainOf(session).pairIndex(charAt(session.text,event.pos-1),char(event.target))>=0;
}

double MetricsEngine::computeHesitationThreshold(double medianMs) {
  return std::max(450.0, medianMs * 2.0);
}

double MetricsEngine::quantileSorted(const std::vector<double>& sorted, double q) {
  if (sorted.empty()) return 0.0;
  const double index = std::clamp(q, 0.0, 1.0) * static_cast<double>(sorted.size() - 1);
  const auto first = static_cast<std::size_t>(index);
  const auto next = std::min(first + 1, sorted.size() - 1);
  return sorted[first] + (sorted[next] - sorted[first]) * (index - static_cast<double>(first));
}

std::optional<double> MetricsEngine::weightedMedian(std::vector<std::pair<double, double>> items) {
  if (items.empty()) return std::nullopt;
  std::stable_sort(items.begin(), items.end(), [](const auto& a, const auto& b) {
    return a.first < b.first;
  });
  const double total = std::accumulate(items.begin(), items.end(), 0.0, [](double sum, const auto& item) {
    return sum + item.second;
  });
  double weight = 0.0;
  for (const auto& [value, sampleWeight] : items) {
    weight += sampleWeight;
    if (weight >= total / 2.0) return value;
  }
  return items.back().first;
}

AggregateStats MetricsEngine::aggregate(const std::vector<SessionRecord>& sessions) {
  AggregateStats result;
  int errors = 0, latN = 0, startN = 0;
  double latSum = 0.0, startSum = 0.0;
  for (const auto& session : sessions) {
    if (!isEnBaselineSession(session) || !trainingPolicy(session).contributesImpact) continue;
    FirstTryPositions positions(session);
    for (const auto& event : session.events) {
      if (event.isBackspace) continue;
      const char target = event.target;
      const char prev = charAt(session.text, event.pos - 1);
      const char next = charAt(session.text, event.pos + 1);
      const auto kind = event.ok ? ErrorKind::Other :
          KeyboardLayout::classifyError(session.text, event.pos, event.typed, session.layout);
      if (!event.ok) {
        const ConfusionKey key{target, event.typed};
        ++result.confusions[key];
        auto& meta = result.confMeta[key];
        ++meta.n;
        ++meta.relations[KeyboardLayout::relation(static_cast<unsigned char>(target), event.typed, session.layout)];
        if (kind == ErrorKind::Ahead) ++meta.ahead;
      }
      if (!event.firstTry) continue;

      auto& letter = result.letters[target];
      ++letter.n;
      if (!event.ok) ++letter.err;

      RawKeyStat* bigram = nullptr;
      const bool swap = outgoing(session,event,next);
      if ((domainOf(session).pairIndex(prev,target)>=0)) {
        bigram = &result.bigrams[{prev, target}];
        ++bigram->n;
        if (!event.ok && !swap && !positions.incomingAlreadyCharged(event.pos)) ++bigram->err;
      }
      if (swap) {
        auto& outgoing = result.bigrams[{target, next}];
        ++outgoing.err;
        if (positions.registerSwap(event.pos)) ++outgoing.n;
      }

      if (domainOf(session).contains(target)) {
        ++result.firstTryLetters;
        if (!event.ok) ++errors;
      }
      if (!event.ok) {
        ++result.errorKinds[kind];
        auto& examples = result.errorExamples[kind];
        if (examples.size() == 6) examples.erase(examples.begin());
        examples.push_back({KeyboardLayout::wordAt(session.text, event.pos), target, event.typed, session.layout});
      }
      if (!event.ok || !event.latMs || *event.latMs >= kLatencyCapMs) continue;

      const double latency = *event.latMs;
      if (domainOf(session).contains(prev)) {
        letter.latSum += latency;
        ++letter.latN;
        if (domainOf(session).contains(target)) {
          latSum += latency;
          ++latN;
        }
      } else if (prev == ' ' && domainOf(session).contains(target)) {
        letter.sLatSum += latency;
        ++letter.sLatN;
        startSum += latency;
        ++startN;
      }
      if (bigram) {
        bigram->latSum += latency;
        ++bigram->latN;
      }
    }
  }
  if (result.firstTryLetters) result.errRate = static_cast<double>(errors) / result.firstTryLetters;
  if (latN) result.meanLat = latSum / latN;
  if (startN) result.startLat = startSum / startN;
  return result;
}

SessionSummary MetricsEngine::computeSummary(const SessionRecord& session) {
  SessionSummary result;
  int latN = 0, probeKeys = 0, probeOk = 0, streak = 0;
  double latSum = 0.0, probeLatSum = 0.0, startSum = 0.0;
  std::vector<double> latencies, inWord;
  std::vector<std::pair<double, Category>> inPairs;
  std::unordered_map<int, double> positionLatency;
  for (const auto& event : session.events) {
    if (event.isBackspace) {
      ++result.backspaces;
      continue;
    }
    const bool probe = trainingPolicy(session).contributesProbe && charAt(session.parts, event.pos) == 'p';
    if (probe) ++probeKeys;
    ++result.keys;
    if (!event.ok) {
      streak = 0;
      if (event.firstTry) {
        ++result.kinds[KeyboardLayout::classifyError(session.text, event.pos, event.typed, session.layout)];
      }
      continue;
    }

    ++result.ok;
    result.maxStreak = std::max(result.maxStreak, ++streak);
    if (probe) ++probeOk;
    if (!event.latMs) continue;
    const double latency = *event.latMs;
    const double capped = std::min(latency, kLatencyCapMs);
    latSum += capped;
    ++latN;
    if (probe) {
      probeLatSum += capped;
      ++result.probeChars;
    }
    if (!event.firstTry || latency >= kLatencyCapMs) continue;
    latencies.push_back(latency);
    positionLatency[event.pos] = latency;
    const char prev = charAt(session.text, event.pos - 1);
    if ((domainOf(session).pairIndex(prev,char(event.target))>=0)) {
      inWord.push_back(latency);
      inPairs.emplace_back(latency, KeyboardLayout::bigramCategory(prev, event.target, session.layout));
    } else if (domainOf(session).contains(char(event.target)) && prev == ' ') {
      startSum += latency;
      ++result.startN;
    }
  }

  result.meanLat = meanOf(latencies);
  const double inMean = meanOf(inWord);
  if (!inWord.empty()) {
    result.inLat = inMean;
    const double sumSquared = std::accumulate(inWord.begin(), inWord.end(), 0.0,
        [inMean](double sum, double value) {
          const double delta = value - inMean;
          return sum + delta * delta;
        });
    if (inMean != 0.0) result.cv = std::sqrt(sumSquared / static_cast<double>(inWord.size())) / inMean;

    auto sorted = inWord;
    std::sort(sorted.begin(), sorted.end());
    result.medIn = quantileSorted(sorted, 0.5);
    const double threshold = computeHesitationThreshold(result.medIn);
    result.hesitations = static_cast<int>(std::count_if(inWord.begin(), inWord.end(),
                                         [threshold](double v) { return v > threshold; }));
  }
  if (result.startN) result.startLat = startSum / result.startN;

  if (inPairs.size() >= 6 && result.medIn > 0.0) {
    std::array<std::vector<double>, kCategories.size()> byCategory;
    std::array<double, kCategories.size()> reference{};
    for (const auto& [latency, category] : inPairs) {
      byCategory[static_cast<std::size_t>(category)].push_back(latency);
    }
    for (std::size_t i = 0; i < byCategory.size(); ++i) {
      auto& samples = byCategory[i];
      if (samples.size() >= 5) {
        std::sort(samples.begin(), samples.end());
        reference[i] = quantileSorted(samples, 0.5);
      } else {
        reference[i] = result.medIn * kCategoryRatio[i];
      }
    }
    std::vector<double> normalized;
    for (const auto& [latency, category] : inPairs) {
      const double ref = reference[static_cast<std::size_t>(category)];
      normalized.push_back(latency / (ref != 0.0 ? ref : result.medIn));
    }
    std::sort(normalized.begin(), normalized.end());
    const double median = quantileSorted(normalized, 0.5);
    if (median != 0.0) {
      result.rhythmIqr = (quantileSorted(normalized, 0.75) - quantileSorted(normalized, 0.25)) / median;
    }
  }

  double preErrorSum = 0.0;
  for (const auto& event : session.events) {
    if (event.isBackspace || !event.firstTry || event.ok) continue;
    double sum = 0.0;
    int n = 0;
    for (int delta = 1; delta <= 3; ++delta) {
      if (const auto it = positionLatency.find(event.pos - delta); it != positionLatency.end()) {
        sum += it->second;
        ++n;
      }
    }
    if (n) {
      preErrorSum += sum / n;
      ++result.preErrN;
    }
  }
  if (result.preErrN >= 3) result.preErrLat = preErrorSum / result.preErrN;

  const double last = session.events.empty() ? 0.0 : session.events.back().tsMs;
  const bool isTest = session.mode == Mode::Test;
  result.durationMs = static_cast<int>(std::round(last));
  if (isTest) result.durationMs = std::max(kTestDurationMs, result.durationMs);
  result.activeWpm = activeWpm(latN, latSum);
  result.wpm = isTest ? (result.ok / 5.0) / (result.durationMs / 60000.0) : result.activeWpm;
  if (result.keys) result.acc = static_cast<double>(result.ok) / result.keys;
  if (isTest && probeKeys == result.keys && !session.drill) {
    result.probeWpm = result.wpm;
    result.probeAcc = result.acc;
  } else {
    if (result.probeChars >= 20) result.probeWpm = activeWpm(result.probeChars, probeLatSum);
    if (probeKeys >= 20) result.probeAcc = static_cast<double>(probeOk) / probeKeys;
  }
  result.errors = result.keys - result.ok;
  result.chars = session.pos;
  result.completedUnits=completedUnits(session);
  result.speedUnit=v3::capabilities(session.track).speedUnit;
  result.speed=result.wpm;
  result.probeSpeed=result.probeWpm.value_or(0);
  if(result.speedUnit!=v3::SpeedUnit::Wpm) {
    result.speed=result.durationMs?result.completedUnits*60000./result.durationMs:0;
    int end=0,probe=0,keys=0;
    for(auto& u:decodedUnits(session)) if(u.start+u.length<=session.pos) {
      end=std::max(end,u.start+u.length);
      probe+=charAt(session.parts,u.start)=='p';
    }
    if(session.track=="code" && session.units.empty()) end=result.completedUnits;
    double ms=0;
    for(auto& e:session.events) {
      if(e.pos>=0 && e.pos<end) {
        keys+=!e.isBackspace;
        if(charAt(session.parts,e.pos)=='p') ms+=e.dtMs;
      }
      if(session.track=="code" && e.firstTry && !e.isBackspace) {
        const char t=charAt(session.text,e.pos);
        auto kind=classifyCodeError(t,e.typed);
        if(!kind.empty()) ++result.codeErrors[kind];
        if(e.ok && sameHandShift(t,e.shift.value_or(ShiftSide::Unknown),session.layout)) ++result.codeErrors["same_hand_shift"];
      }
    }
    result.keysPerUnit=result.completedUnits?double(keys)/result.completedUnits:0;
    result.probeSpeed=session.drill?0:isTest?result.speed:ms>0?probe*60000./ms:0;
  }
  if(result.speedUnit!=v3::SpeedUnit::Wpm && probeKeys>0) result.probeAcc=double(probeOk)/probeKeys;
  result.hasProbe=result.probeSpeed>0 && result.probeChars>0 && trainingPolicy(session).contributesProbe;
  return result;
}

HistoryCache::Features HistoryCache::extract(const SessionRecord& session) {
  Features result;
  result.eventCount = session.events.size();
  if (!isEnBaselineSession(session) || !trainingPolicy(session).contributesImpact) return result;
  result.adaptive = true;
  result.observations.reserve(session.events.size());
  FirstTryPositions positions(session);
  std::unordered_set<int> errors;
  for (const auto& ev : session.events) {
    if (!ev.isBackspace && !ev.ok) errors.insert(ev.pos);
  }
  for (const auto& ev : session.events) {
    if (ev.isBackspace) continue;
    const char prev = charAt(session.text, ev.pos - 1);
    bool error = false;
    if (ev.firstTry && !ev.ok) {
      const char next = charAt(session.text, ev.pos + 1);
      if (outgoing(session,ev,next)) {
        result.observations.push_back({-1, ev.target, next,
            KeyboardLayout::bigramCategory(ev.target, next, session.layout), positions.registerSwap(ev.pos), true});
      } else {
        error = !positions.incomingAlreadyCharged(ev.pos);
      }
    }
    if (!(domainOf(session).pairIndex(prev,char(ev.target))>=0)) continue;
    double lat = -1;
    if (ev.ok && ev.latMs) {
      if (errors.contains(ev.pos)) result.recovery.push_back(std::min(*ev.latMs, 3000.0));
      else if (!errors.contains(ev.pos - 1) && *ev.latMs < kLatencyCapMs) lat = *ev.latMs;
    }
    if (ev.firstTry || lat >= 0) {
      result.observations.push_back({lat, prev, ev.target,
          KeyboardLayout::bigramCategory(prev, ev.target, session.layout), ev.firstTry, error});
    }
  }
  if (trainingPolicy(session).contributesRotation) {
    for (const auto& obs : result.observations) {
      if (!obs.attempt) continue;
      const auto target = static_cast<std::size_t>(maxKeys.indexOf(obs.to));
      ++result.fresh[target];
      ++result.fresh[static_cast<std::size_t>(maxKeys.size()+maxKeys.pairIndex(obs.from,obs.to))];
    }
  }
  return result;
}

int HistoryCache::freshAttempts(std::size_t start, std::string_view key) const {
  if ((key.size() != 1 && key.size() != 2) || !std::all_of(key.begin(), key.end(), [](char c){return maxKeys.contains(c); })) return 0;
  auto index = static_cast<std::size_t>(maxKeys.indexOf(key.back()));
  if (key.size() == 2) index = static_cast<std::size_t>(maxKeys.size()+maxKeys.pairIndex(key.front(),key.back()));
  int n = 0;
  for (std::size_t i = start; i < features_.size(); ++i) n += features_[i].fresh[index];
  return n;
}

std::shared_ptr<const ImpactModel> HistoryCache::prefix(std::size_t end) {
  if (end > features_.size()) throw std::out_of_range("Invalid history prefix");
  if (auto it = prefixes_.find(end); it != prefixes_.end()) return it->second;
  auto model = std::make_shared<const ImpactModel>(buildImpact(std::span(features_).first(end)));
  prefixes_.emplace(end, model);
  if (prefixes_.size() > 64) prefixes_.erase(prefixes_.begin());
  return model;
}

ImpactModel HistoryCache::impact() const {
  return buildImpact(features_);
}

ImpactModel MetricsEngine::computeImpact(std::span<const SessionRecord> sessions, std::optional<KeyboardLayoutId> layout) {
  const HistoryCache scope(layout);
  std::vector<HistoryCache::Features> features;
  features.reserve(sessions.size());
  for (const auto& session : sessions) features.push_back(scope.covers(session) ? HistoryCache::extract(session) : HistoryCache::Features{});
  return HistoryCache::buildImpact(features);
}

ImpactModel HistoryCache::buildImpact(std::span<const Features> features) {
  struct CategorySamples {
    std::vector<std::pair<double, double>> latency;
    double n = 0.0;
    double errors = 0.0;
  };

  ImpactModel result;
  std::array<CategorySamples, kCategories.size()> categorySamples;
  std::vector<std::string> bigramOrder;
  std::map<std::string, std::map<Category, double>> latencyWeights;
  double inSum = 0.0, inWeight = 0.0, errorWeight = 0.0;
  std::vector<std::pair<double, double>> recovery;
  std::array<BigramImpact*, maxKeys.pairCount()> pairs{};
  const auto pairId = [](char a, char b) { return static_cast<std::size_t>(maxKeys.pairIndex(a,b)); };
  const auto getBigram = [&](char a, char b, Category cat) -> BigramImpact& {
    auto& pair = pairs[pairId(a, b)];
    if (pair) return *pair;
    auto [it, inserted] = result.bigrams.try_emplace(std::string{a, b});
    if (inserted) {
      bigramOrder.push_back(it->first);
      it->second.key = it->first;
      it->second.cat = cat;
    }
    pair = &it->second;
    return *pair;
  };
  // Fixed eighth roots keep decay identical across libm and JavaScript engines.
  constexpr std::array decay{1.0, 0.9170040432046712, 0.8408964152537145, 0.7711054127039704,
                             0.7071067811865476, 0.6484197773255048, 0.5946035575013605, 0.5452538663326288};
  static_assert(kHalfLifeSessions == decay.size());
  std::vector<double> weights(features.size());
  std::size_t age = 0;
  for (std::size_t i = features.size(); i-- > 0;) {
    if (!features[i].adaptive) continue;
    weights[i] = std::ldexp(decay[age % decay.size()], -static_cast<int>(age / decay.size()));
    ++age;
  }
  for (std::size_t i = 0; i < features.size(); ++i) {
    const double w = weights[i];
    for (const auto lat : features[i].recovery) {
      recovery.emplace_back(lat, w);
      errorWeight += w;
    }
    for (const auto& obs : features[i].observations) {
      auto& b = getBigram(obs.from, obs.to, obs.category);
      auto& samples = categorySamples[static_cast<std::size_t>(obs.category)];
      if (obs.attempt) {
        b.n += w;
        b.w2 += w * w;
        b.categoryWeights[obs.category] += w;
        samples.n += w;
      }
      if (obs.error) {
        b.err += w;
        samples.errors += w;
      }
      const double lat = obs.latency;
      if (lat < 0) continue;
      b.latSum += w * lat;
      b.latN += w;
      b.latSqSum += w * lat * lat;
      b.latW2 += w * w;
      latencyWeights[b.key][obs.category] += w;
      samples.latency.emplace_back(lat, w);
      inSum += w * lat;
      inWeight += w;
    }
  }

  if (inWeight > 0.0) result.meanIn = inSum / inWeight;

  std::vector<std::pair<double, double>> allLatencies;
  double totalN = 0.0, totalErrors = 0.0;
  for (const auto& samples : categorySamples) {
    allLatencies.insert(allLatencies.end(), samples.latency.begin(), samples.latency.end());
    totalN += samples.n;
    totalErrors += samples.errors;
  }
  result.medIn = MetricsEngine::weightedMedian(std::move(allLatencies)).value_or(result.meanIn);
  if (errorWeight >= 5.0) {
    result.errCost = std::clamp(*MetricsEngine::weightedMedian(std::move(recovery)) - result.medIn, 150.0, 1200.0);
  }
  const double overallError = totalErrors / std::max(1.0, totalN);
  for (const auto category : kCategories) {
    auto& samples = categorySamples[static_cast<std::size_t>(category)];
    const double expected = samples.latency.size() >= 20 ?
        *MetricsEngine::weightedMedian(std::move(samples.latency)) : result.medIn;
    result.categories[category] = {expected, samples.n >= 20.0 ? samples.errors / samples.n :
                                 overallError, samples.n};
  }
  const double skewGap = std::max(0.0, result.meanIn - result.medIn);
  const auto finish = [&](auto& x, double sum, double sqSum, double exp, double delta, double freq, double zLat) {
    x.nEff = x.w2 > 0 ? x.n * x.n / x.w2 : 0;
    x.latNEff = x.latW2 > 0 ? x.latN * x.latN / x.latW2 : 0;
    const double mean = x.latN > 0 ? sum / x.latN : 0;
    const double rawVar = x.latN > 0 ? std::max(0.0, sqSum / x.latN - mean * mean) : 0;
    const double prior = 0.35 * exp;
    const double postVar = (x.latN * rawVar + kLatSmoothingK * (prior * prior)) / (x.latN + kLatSmoothingK);
    x.seLat = std::sqrt(postVar * x.latW2) / (x.latN + kLatSmoothingK);
    x.errS = (x.err + kErrSmoothingK * x.catErr) / (x.n + kErrSmoothingK);
    x.seErr = std::sqrt(std::max(0.0, x.errS * (1 - x.errS)) * x.w2) /
              (x.n + kErrSmoothingK) * result.errCost;
    x.exLat = std::max(0.0, delta);
    x.exErr = std::max(0.0, x.errS - x.catErr) * result.errCost;
    x.excess = x.exLat + x.exErr;
    x.impact = freq * x.excess;
    const double latMargin = zLat * x.seLat;
    const double errMargin = kErrZ * x.seErr;
    x.excessLow = std::max(0.0, x.excess - std::sqrt(latMargin * latMargin + errMargin * errMargin));
    x.impactLow = freq * x.excessLow;
    const double threshold = thresholdMs(result.medIn);
    x.needsRetest = x.excess >= threshold && x.excessLow < kMinExcessLowMs && x.n >= 2;
  };
  for (const auto& key : bigramOrder) {
    auto& b = result.bigrams.at(key);
    // A pair can change category across layouts. Mix the error baseline by attempts
    // and the latency baseline by clean latency samples, never by the current UI layout.
    const auto& latWeights = latencyWeights[key];
    if (b.categoryWeights.size() > 1 || latWeights.size() > 1 ||
        (!b.categoryWeights.empty() && !latWeights.empty() &&
         b.categoryWeights.begin()->first != latWeights.begin()->first)) {
      double dominant = -1.0;
      for (const auto& [category, n] : b.categoryWeights) {
        if (n > dominant) { dominant = n; b.cat = category; }
        if (b.n > 0) b.catErr += result.categories.at(category).errorRate * (n / b.n);
      }
      const auto& baselineWeights = b.latN > 0 ? latWeights : b.categoryWeights;
      const double total = b.latN > 0 ? b.latN : b.n;
      if (total > 0) {
        for (const auto& [category, n] : baselineWeights) b.exp += result.categories.at(category).expectedLatMs * (n / total);
      }
    } else {
      if (!b.categoryWeights.empty()) b.cat = b.categoryWeights.begin()->first;
      else if (!latWeights.empty()) b.cat = latWeights.begin()->first;
      const auto& baseline = result.categories.at(b.cat);
      b.exp = baseline.expectedLatMs;
      b.catErr = baseline.errorRate;
    }
    if (b.latN > 0.0) b.lat = b.latSum / b.latN;
    b.latS = (b.latSum + kLatSmoothingK * b.exp) / (b.latN + kLatSmoothingK);
    b.exLatSigned = (b.latSum - b.latN * (b.exp + skewGap)) / (b.latN + kLatSmoothingK);
    b.freq = WordBank::instance().bigramFrequency(key);
    finish(b, b.latSum, b.latSqSum, b.exp, b.exLatSigned, b.freq, kBigramLatZ);

    auto& l = result.letters[key[1]];
    l.key = key[1];
    l.n += b.n;
    l.w2 += b.w2;
    l.err += b.err;
    l.catErr += b.catErr * b.n;
    l.latSum += b.latSum;
    l.latN += b.latN;
    l.latW2 += b.latW2;
    l.expSum += b.exp * b.latN;
  }
  // Pool signed residuals before truncating, including fast incoming transitions.
  for (std::size_t i = 0; i < features.size(); ++i) {
    for (const auto& obs : features[i].observations) {
      if (obs.latency < 0) continue;
      const auto& b = *pairs[pairId(obs.from, obs.to)];
      auto& l = result.letters.at(obs.to);
      const double r = obs.latency - b.exp;
      l.resSum += weights[i] * r;
      l.resSqSum += weights[i] * r * r;
    }
  }
  for (auto& [key, l] : result.letters) {
    for (char prev = 'a'; prev <= 'z'; ++prev) l.fw += WordBank::instance().bigramFrequency({prev, key});
    if (l.latN > 0) {
      l.lat = l.latSum / l.latN;
      l.exp = l.expSum / l.latN;
      l.exLatSigned = (l.resSum - l.latN * skewGap) / (l.latN + kLatSmoothingK);
    }
    if (l.n > 0) l.catErr /= l.n;
    finish(l, l.resSum, l.resSqSum, l.exp.value_or(result.medIn), l.exLatSigned.value_or(0), l.fw, kLetterLatZ);
    l.exLatSum = l.resSum;
    l.exErrSum = l.exErr * l.n;
  }
  return result;
}

std::vector<std::string> MetricsEngine::extractDrillWords(const SessionRecord& session,
                                                         const SessionSummary& summary) {
  std::vector<std::string> words;
  std::unordered_map<std::string, std::pair<int, double>> severity;
  const double threshold = computeHesitationThreshold(summary.medIn);
  for (const auto& event : session.events) {
    if (event.isBackspace) continue;
    const bool slow = event.ok && event.firstTry && event.latMs &&
        *event.latMs < kLatencyCapMs && *event.latMs > threshold &&
        isInWordTransition(session, event);
    if (event.ok && !slow) continue;
    auto word = KeyboardLayout::wordAt(session.text, event.pos);
    if (word.empty() || !std::all_of(word.begin(), word.end(), [&](char c){return domainOf(session).contains(c); })) continue;
    auto [it, inserted] = severity.try_emplace(word);
    if (inserted) words.push_back(std::move(word));
    auto& [errors, delay] = it->second;
    if (!event.ok) ++errors;
    if (slow) delay += *event.latMs - threshold;
  }
  if (words.size() > kDrillWordCount) {
    std::stable_sort(words.begin(), words.end(), [&](const auto& left, const auto& right) {
      return severity.at(left) > severity.at(right);
    });
    words.resize(kDrillWordCount);
  }
  return words;
}

ItemDetailReport MetricsEngine::buildItemDetail(const std::vector<SessionRecord>& sessions,
                                                bool isLetter, const std::string& key) {
  ItemDetailReport result{isLetter, key, {}, {}, {}, {}, {}};
  if (key.size() != (isLetter ? 1U : 2U)) return result;

  std::vector<std::pair<std::string, RawKeyStat>> words;
  std::unordered_map<std::string, std::size_t> wordIndices;
  std::map<ConfusionKey, std::size_t> confusionIndices;
  std::map<std::tuple<char, char32_t, ErrorKind>, std::size_t> entryIndices;
  for (const auto& session : sessions) {
    if (!isEnBaselineSession(session) || !trainingPolicy(session).contributesImpact) continue;
    RawKeyStat item;
    std::optional<FirstTryPositions> positions;
    if (!isLetter) positions.emplace(session);

    for (const auto& event : session.events) {
      if (event.isBackspace || !event.firstTry) continue;
      const char prev = charAt(session.text, event.pos - 1);
      const char next = charAt(session.text, event.pos + 1);
      const char target = event.target;
      const bool hit = isLetter ? target == key[0] :
          (domainOf(session).pairIndex(prev,target)>=0) && prev == key[0] && target == key[1];
      const auto kind = event.ok ? ErrorKind::Other :
          KeyboardLayout::classifyError(session.text, event.pos, event.typed, session.layout);
      const bool swap = !isLetter && outgoing(session,event,next);
      const bool swapHit = swap && target == key[0] && next == key[1];
      const bool incomingError = hit && !event.ok && !swap &&
          (isLetter || !positions->incomingAlreadyCharged(event.pos));
      const bool charged = swapHit || incomingError;
      const bool needsSample = swap && positions->registerSwap(event.pos);
      const bool sample = hit || (swapHit && needsSample);
      if (!sample && !charged) continue;
      const bool inWordLatency = event.ok && event.latMs && *event.latMs < kLatencyCapMs &&
          (domainOf(session).pairIndex(prev,target)>=0);
      const auto word = KeyboardLayout::wordAt(session.text, event.pos);
      const auto [wordIt, newWord] = wordIndices.try_emplace(word, words.size());
      if (newWord) words.emplace_back(word, RawKeyStat{});
      auto& stat = words[wordIt->second].second;
      if (sample) {
        ++item.n;
        ++stat.n;
      }
      if (charged) {
        ++item.err;
        ++stat.err;
        const auto [entry, inserted] = entryIndices.try_emplace(std::tuple{target, event.typed, kind}, result.confusions.size());
        if (inserted) result.confusions.push_back({target, event.typed, kind, 0});
        ++result.confusions[entry->second].count;
        const ConfusionKey typed{target, event.typed};
        const auto [confIt, newConfusion] = confusionIndices.try_emplace(typed, result.topConfusions.size());
        if (newConfusion) result.topConfusions.emplace_back(typed, 0);
        ++result.topConfusions[confIt->second].second;
      } else if (inWordLatency) {
        item.latSum += *event.latMs;
        ++item.latN;
        stat.latSum += *event.latMs;
        ++stat.latN;
      }
    }
    if (item.n >= 2) {
      result.history.push_back({session.id, session.startedAtMs, item.n, item.err,
                                item.meanLat(), item.errRate()});
    }
  }

  if (isLetter) {
    const auto impact = computeImpact(sessions);
    for (const auto& [bigram, stat] : impact.bigrams) {
      if (bigram[1] == key[0] && stat.n >= 2.0) result.topSlowBigrams.emplace_back(bigram, stat.impact);
    }
    std::stable_sort(result.topSlowBigrams.begin(), result.topSlowBigrams.end(),
                     [](const auto& a, const auto& b) {
                       return a.second != b.second ? a.second > b.second : a.first < b.first;
                     });
    if (result.topSlowBigrams.size() > 6) result.topSlowBigrams.resize(6);
  }
  std::stable_sort(result.confusions.begin(), result.confusions.end(),
                   [](const auto& left, const auto& right) { return left.count > right.count; });
  if (result.confusions.size() > 6) result.confusions.resize(6);
  std::stable_sort(result.topConfusions.begin(), result.topConfusions.end(),
                   [](const auto& a, const auto& b) { return a.second > b.second; });
  if (result.topConfusions.size() > 5) result.topConfusions.resize(5);

  std::stable_sort(words.begin(), words.end(), [](const auto& a, const auto& b) {
    if (a.second.err != b.second.err) return a.second.err > b.second.err;
    return a.second.meanLat().value_or(0.0) > b.second.meanLat().value_or(0.0);
  });
  for (const auto& [word, stat] : words) {
    if (!stat.err && !stat.latN) continue;
    result.topSlowWords.push_back({word, stat.meanLat().value_or(0.0), stat.n});
    if (result.topSlowWords.size() == 6) break;
  }
  return result;
}

} // namespace weakkey::core

namespace weakkey::core {
namespace {
using namespace weakkey::v3;
void materialize(RawMoment& m,int k) {
  const double d=decayByKeystrokes(k-m.lastK);
  m.latW*=d;
  m.latW2*=d*d;
  m.logSum*=d;
  m.logSqSum*=d;
  m.attempts*=d;
  m.attemptW2*=d*d;
  m.errors*=d;
  m.muSum*=d;
  m.rateSum*=d;
  m.lastK=k;
}
struct Base {double mu,p;};
Base baseline(const RawMoment& m,Base parent,double lat,double err) {
  return {(m.logSum+lat*parent.mu)/(m.latW+lat),(m.errors+err*parent.p)/(m.attempts+err)};
}
CausalReasonVM reason(const RawMoment& m,Base common,const ScopeHealthVM& h,bool letter=false,double kLat=kLatSmoothingK) {
  const double w=m.latW,n=m.attempts;
  const double mu=w>0?m.muSum/w:common.mu,rate=n>0?m.rateSum/n:0;
  const double b=expBounded(mu),delta=m.logSum/(w+kLat);
  const double latency=b*expm1Bounded(delta);
  const double cost=std::max(0.,m.errors/(n+kErrSmoothingK))*h.errCost;
  constexpr double sigma=.35;
  const double variance=(std::max(0.,m.logSqSum-(w>0?m.logSum*m.logSum/w:0))+kLat*(sigma*sigma))/(w+kLat);
  const double lm=(letter?kLetterLatZ:kBigramLatZ)*1.075*b*std::sqrt(variance*m.latW2)/(w+kLat);
  const double p=rate+m.errors/(n+kErrSmoothingK);
  const double em=kErrZ*h.errCost*std::sqrt(std::max(0.,p*(1-p))*m.attemptW2)/(n+kErrSmoothingK);
  const double excess=std::max(0.,latency)+cost;
  const double low=std::max(0.,excess-std::sqrt(lm*lm+em*em));
  const double eff=m.attemptW2>0?n*n/m.attemptW2:0;
  const char* tier=excess<thresholdMs(h.medIn)?"explore":
      eff>=kMinEffectiveN && low>=kMinExcessLowMs?"train":"needsRetest";
  return {b,expBounded(mu+delta),latency,cost,low,eff,n,m.errors+m.rateSum,tier};
}
double medianBin(const auto& hist,double fallback) {
  auto n=std::accumulate(hist.begin(),hist.end(),std::int64_t{});
  if (n) for (std::size_t i=0;i<hist.size();++i)
    if ((n-=2LL*hist[i])<=0) return static_cast<double>(i);
  return fallback;
}
constexpr std::string_view plain="\x60""1234567890-=[]\\;',./abcdefghijklmnopqrstuvwxyz";
constexpr std::string_view shifted="~!@#$%^&*()_+{}|:\"<>?ABCDEFGHIJKLMNOPQRSTUVWXYZ";
char physical(char t) {
  auto i=shifted.find(t);
  return i==shifted.npos?t:plain[i];
}
bool symbol(char c) {
  return c>32 && c<=126 && !isLowerLetter(c) && !(c>='A' && c<='Z');
}
}
std::string classifyCodeError(char t,char32_t typed) {
  if (typed>126 || typed==static_cast<unsigned char>(t)) return {};
  char k=static_cast<char>(typed);
  if (physical(t)==k) return "shift_missed";
  if (physical(k)==t) return "shift_extra";
  constexpr std::string_view brackets="()[]{}<>";
  return brackets.find(t)!=brackets.npos && brackets.find(k)!=brackets.npos?"bracket_mismatch":"";
}
bool sameHandShift(char t,ShiftSide side,KeyboardLayoutId layout) {
  if (side==ShiftSide::Unknown || physical(t)==t) return false;
  auto hand=KeyboardLayout::hand(static_cast<unsigned char>(physical(t)),layout);
  return hand && ((*hand==Hand::Left)==(side==ShiftSide::L));
}
std::vector<PreparedUnit> decodedUnits(const SessionRecord& s) {
  std::vector<PreparedUnit> result;
  for(auto& raw:s.units) {
    auto u=decodeUnit(raw);
    if(u.start>=0 && u.length>0 && static_cast<std::size_t>(u.start)+static_cast<std::size_t>(u.length)<=s.text.size())
      result.push_back(std::move(u));
  }
  return result;
}
int completedUnits(const SessionRecord& s) {
  if(s.track=="en" || s.track=="keys" || (s.track=="code" && s.units.empty())) return std::clamp(s.pos,0,static_cast<int>(s.text.size()));
  int count=0;
  for(auto& raw:s.units) {
    const auto u=decodeUnit(raw);
    if(u.start>=0 && u.length>0 && static_cast<std::size_t>(u.start)+static_cast<std::size_t>(u.length)<=s.text.size() &&
       u.start+u.length<=s.pos) ++count;
  }
  return count;
}
std::vector<std::string> channelsAt(std::string_view track,std::string_view text,int p,const PreparedUnit* u) {
  const auto i=static_cast<std::size_t>(p);
  char t=text[i],a=p?text[i-1]:0;
  std::vector<std::string> ids;
  if(track=="code") {
    if(symbol(t)) ids.push_back(std::string("sym:")+t);
    if(symbol(a)&&symbol(t)) ids.push_back("cpair:"+std::string{a,t});
    return ids;
  }
  if(t==' ') return ids;
  ids.emplace_back(1,t);
  if(track=="en") {
    if(p && a!=' ') ids.push_back({a,t});
    return ids;
  }
  const auto* info=u?lookupSyllable(u->syllable):nullptr;
  if(!info) return ids;
  int offset=p-u->start;
  if(track=="zh-quanpin") {
    auto len=info->initialId==kZeroInitialId?0:kInitials23[info->initialId].size();
    ids.push_back("dim:"+std::to_string(static_cast<std::size_t>(offset)<len?info->initialId:24+info->finalId));
    if(!len && !offset) ids.push_back("dim:23");
    ids.push_back("syl:"+u->syllable);
  } else if(track=="zh-shuangpin") {
    if(offset) ids.push_back(std::string("final:")+t+":"+std::string(kFinals34[info->finalId]));
    if(p && a!=' ') ids.push_back((offset?"in_syllable:":"cross_syllable:")+std::string{a,t});
  }
  return ids;
}
std::vector<std::vector<std::string>> sessionChannels(const SessionRecord& s) {
  auto units=decodedUnits(s);
  std::vector<std::vector<std::string>> result;
  std::size_t j=0;
  for(int p=0;p<static_cast<int>(s.text.size());++p) {
    while(j<units.size() && units[j].start+units[j].length<=p) ++j;
    result.push_back(channelsAt(s.track,s.text,p,j<units.size() && units[j].start<=p?&units[j]:nullptr));
  }
  return result;
}
bool matchesWeaknessSubTab(std::string_view tr,int idx,std::string_view k) {
  if(idx<0 || idx>2) return false;
  const bool key=k.size()==1 && k!=" ";
  if(tr=="en") return idx==0?key:idx==1 && k.size()==2 && k.find(' ')==k.npos;
  if(tr=="keys") return idx==0 && key;
  if(tr=="zh-quanpin") return idx==0?key:k.starts_with(idx==1?"dim:":"syl:");
  if(tr=="zh-shuangpin") return idx==0?(key||k.starts_with("final:")):
      k.starts_with(idx==1?"in_syllable:":"cross_syllable:");
  return tr=="code" && k.starts_with(idx==0?"sym:":idx==1?"cpair:":"shift:");
}

TrackBaseStats computeTrackBaseStats(std::span<const SessionRecord> sessions) {
  TrackBaseStats out;
  double firstSum=0, symSum=0, plainSum=0;
  int firstN=0, symN=0, plainN=0;
  for(const auto& s:sessions) {
    if(!trainingPolicy(s).contributesImpact) continue;
    const bool zh=v3::capabilities(s.track).isChinese, code=s.track=="code";
    const auto units=zh?decodedUnits(s):std::vector<PreparedUnit>{};
    std::size_t i=0;
    for(const auto& e:s.events) {
      if(!e.firstTry || e.isBackspace || e.pos<0 || std::size_t(e.pos)>=s.text.size()) continue;
      const auto p=static_cast<std::size_t>(e.pos);
      const char t=s.text[p];
      ++out.firstTryN;
      if(!e.ok) {
        ++out.firstTryErrors;
        ++out.confusions[{t,e.typed}];
        if(code) {
          const auto kind=classifyCodeError(t,e.typed);
          if(kind=="shift_missed") ++out.shiftMissed;
          else if(kind=="shift_extra") ++out.shiftExtra;
          else if(kind=="bracket_mismatch") ++out.bracketMismatch;
          else ++out.other;
        } else if(zh && t!=' ') {
          while(i<units.size() && units[i].start+units[i].length<=e.pos) ++i;
          if(i<units.size() && units[i].start<=e.pos) {
            auto d=diagnosis(s,e,&units[i],i?std::string_view(units[i-1].syllable):std::string_view{});
            if(d.phonetic!=PhoneticErrorKind::None)
              ++out.phonetic.counts[std::string(phoneticErrorKindToString(d.phonetic))];
          }
        }
        continue;
      }
      // Posture is measured on correct first attempts requiring Shift.
      if(code && physical(t)!=t) {
        const auto side=e.shift.value_or(ShiftSide::Unknown);
        if(side==ShiftSide::L) ++out.leftShift;
        else if(side==ShiftSide::R) ++out.rightShift;
        else ++out.unknownShift;
        if(sameHandShift(t,side,s.layout)) {
          ++out.sameHandShift;
          if(symbol(t)) ++out.sameHandBySymbol[t];
        }
      }
      if(!e.pos || e.nullDt || t<=' ' || !(e.dtMs>0 && e.dtMs<=2000)) continue;
      if(s.text[p-1]<=' ') { firstSum+=e.dtMs; ++firstN; continue; }
      out.latSum+=e.dtMs;
      ++out.latN;
      if(code) {
        if(symbol(t)) {symSum+=e.dtMs; ++symN;}
        else {plainSum+=e.dtMs; ++plainN;}
      }
    }
  }
  if(out.latN) out.meanKeyLatMs=out.latSum/out.latN;
  if(firstN && out.latN) out.firstKeyExtraMs=firstSum/firstN-*out.meanKeyLatMs;
  if(symN && plainN) out.symbolExtraMs=symSum/symN-plainSum/plainN;
  return out;
}

UnitRoundStats computeUnitRoundStats(const SessionRecord& s,std::string_view id) {
  UnitRoundStats r;
  if(!trainingPolicy(s).contributesImpact) return r;
  const auto channels=sessionChannels(s);
  for(const auto& e:s.events) {
    if(!e.firstTry || e.isBackspace || e.pos<0 || std::size_t(e.pos)>=channels.size()) continue;
    const auto& ids=channels[static_cast<std::size_t>(e.pos)];
    const char t=s.text[static_cast<std::size_t>(e.pos)];
    const auto side=e.shift.value_or(ShiftSide::Unknown);
    const bool shift=s.track=="code" && physical(t)!=t && side!=ShiftSide::Unknown &&
        (id==(side==ShiftSide::L?"shift:L":"shift:R") || (id=="shift:same_hand" && sameHandShift(t,side,s.layout)));
    if(!shift && std::find(ids.begin(),ids.end(),id)==ids.end()) continue;
    ++r.attempts;
    if(!e.ok) {++r.errors; ++r.confusions[{t,e.typed}];}
    else if(e.latMs && *e.latMs>0 && *e.latMs<=2000) {r.latSum+=*e.latMs; ++r.latN;}
    if(s.track=="code") {
      auto p=std::size_t(e.pos);
      auto start=p && s.text[p-1]!='\n'?s.text.rfind('\n',p-1)+1:p;
      ++r.fragments[s.text.substr(start,std::min<std::size_t>(160,s.text.find('\n',p)-start))];
    }
  }
  return r;
}
std::vector<SessionRecord> asPlainRounds(std::span<const SessionRecord> sessions) {
  std::vector<SessionRecord> out(sessions.begin(),sessions.end());
  for(auto& s:out) {s.track="en";s.schemeId="none";s.source="builtin";}
  return out;
}
std::map<char,RawKeyStat> heatmapV3(std::span<const SessionRecord> sessions,const ScopeKey& scope) {
  std::map<char,RawKeyStat> out;
  for(auto& s:sessions) if(trainingScope(s)==scope) for(auto& e:s.events) {
    char t=charAt(s.text,e.pos);
    if(!e.firstTry || e.isBackspace || !t) continue;
    auto& v=out[physical(t)];
    ++v.n;
    v.err+=!e.ok;
    if(e.ok && e.latMs && *e.latMs>0 && *e.latMs<kLatencyCapMs) {v.latSum+=*e.latMs; ++v.latN;}
  }
  return out;
}
std::map<std::string,int> zhErrorCounts(std::span<const SessionRecord> sessions,std::string_view key,std::optional<ScopeKey> scope) {
  std::map<std::string,int> counts;
  for(auto& s:sessions) if(trainingPolicy(s).contributesImpact && capabilities(s.track).isChinese && (!scope || trainingScope(s)==*scope)) {
    auto ids=sessionChannels(s);
    std::istringstream input(s.displayText);
    std::vector<std::string> words;
    for(std::string w;input>>w;) words.push_back(w);
    auto units=decodedUnits(s);
    for(auto& e:s.events) if(e.firstTry && !e.ok && !e.isBackspace && e.pos>=0 && static_cast<std::size_t>(e.pos)<ids.size()) {
      auto& keys=ids[static_cast<std::size_t>(e.pos)];
      if(!key.empty() && std::find(keys.begin(),keys.end(),key)==keys.end()) continue;
      for(auto& u:units) if(u.start<=e.pos && e.pos<u.start+u.length && static_cast<std::size_t>(u.word)<words.size()) {
        ++counts[words[static_cast<std::size_t>(u.word)]];
        break;
      }
    }
  }
  return counts;
}
std::vector<std::string> extractZhErrorWords(std::span<const SessionRecord> sessions,std::string_view key) {
  auto counts=zhErrorCounts(sessions,key);
  std::vector<std::string> out;
  for(auto& [word,n]:counts) out.push_back(word);
  std::stable_sort(out.begin(),out.end(),[&](auto& a,auto& b){return counts[a]>counts[b];});
  return out;
}
bool impactBefore(const CausalReasonVM& a,std::string_view ka,const CausalReasonVM& b,std::string_view kb) {
  if(a.hasSamples!=b.hasSamples) return a.hasSamples;
  if(a.savedSecPerK!=b.savedSecPerK) return a.savedSecPerK>b.savedSecPerK;
  return a.excessLowMs!=b.excessLowMs?a.excessLowMs>b.excessLowMs:ka<kb;
}
double unitExcess(const CausalReasonVM& u) {return std::max(0.,u.latencyDeltaMs)+u.errorCostMs;}
namespace {
std::vector<ContextPool> contextOf(std::string_view track,KeyboardLayoutId layout,char a,char t,bool first,bool crossing) {
  if(first) return {{"initial",1,1}};
  if(track=="code") {
    const bool shift=physical(t)!=t;
    const std::string kind=shift?"shift":t>='0'&&t<='9'?"digit":symbol(t)?"plain":"";
    // After a space comes the next token, and reading it takes time.
    if(a==' ') {
      if(kind.empty()) return {{"gap",1,1}};
      return {{"gap:"+kind,10,40},{"gap",1,1}};
    }
    if(kind.empty()) return {{"letter",1,1},{"global",1,1}};
    // Two symbols in a row also depend on whether Shift has to change in between.
    const std::string pool=!symbol(a)?"symbol:"+kind:
        std::string(shift?"pair:shift":"pair:plain")+(shift==(physical(a)!=a)?"":":switch");
    return {{pool,10,80},{"symbol",1,1},{"global",1,1}};
  }
  const int leaf=physicalLeaf(a,t,layout);
  const auto c=std::to_string(leafCategory(leaf));
  if(crossing) return {{"cross:"+c,40,80},{"cross",20,40},{"global",1,1}};
  return {{"leaf:"+std::to_string(leaf),60,120},{"cat:"+c,40,80},{"global",1,1}};
}
}
EngineV3::EngineV3(ScopeKey scope):scope_(std::move(scope)) {
  if (!isValidTrackScheme(scope_.track,scope_.schemeId)) {
    auto track=parseTrack(scope_.track);
    if(!track) throw std::invalid_argument("unknown track");
    scope_.schemeId=toString(defaultSchemeForTrack(*track));
  }
  // An isolated deck has its own frequencies. Only untargeted keys can tell them.
  if(scope_.partitionId.empty()) reference_=referenceFrequency(scope_.track,scope_.schemeId);
}
RawMoment EngineV3::read(const Moments& from,const std::string& id) const {
  auto it=from.find(id);
  auto m=it==from.end()?RawMoment{}:it->second;
  materialize(m,health_.keystrokes);
  return m;
}
void EngineV3::add(Moments& to,const std::string& id,int k,double y,bool error,double mu,double rate) {
  auto& m=to[id];
  materialize(m,k);
  ++m.attempts;
  ++m.attemptW2;
  m.errors+=static_cast<double>(error)-rate;
  ++m.freshCount;
  m.rateSum+=rate;
  if (y>0) {
    const double r=y-mu;
    ++m.latW;
    ++m.latW2;
    m.logSum+=r;
    m.logSqSum+=r*r;
    m.muSum+=mu;
  }
}
// Expected log latency and error rate for a key. Its own share of every pool is left out.
void EngineV3::expect(Observation& o,double median) const {
  Base base{median,0};
  for(auto it=o.context.rbegin();it!=o.context.rend();++it) {
    auto m=read(pools_,it->id);
    const auto own=read(pools_,it->id+'|'+o.t);
    m.latW=std::max(0.,m.latW-own.latW);
    m.logSum=std::max(0.,m.logSum-own.logSum);
    m.attempts=std::max(0.,m.attempts-own.attempts);
    m.errors=std::max(0.,m.errors-own.errors);
    base=baseline(m,base,it->lat,it->err);
  }
  o.mu=base.mu;
  o.rate=base.p;
}
bool EngineV3::append(const SessionRecord& s) {
  if (!trainingPolicy(s).contributesImpact || trainingScope(s)!=scope_) return false;
  auto& h=health_;
  h.maxObservedTsMs=std::max(h.maxObservedTsMs,s.startedAtMs);
  h.maxObservedDay=std::max(h.maxObservedDay,static_cast<int>((s.startedAtMs+60000LL*s.utcOffsetMin)/86400000));
  if (!s.drill) ++h.regularSeq;
  const auto d=domainOf(s);
  const bool code=s.track=="code";
  const auto targeted=[&](int p) {
    return static_cast<std::size_t>(p)<s.parts.size() && s.parts[static_cast<std::size_t>(p)]=='t' && !s.focus.empty();
  };
  // Finished text that nobody picked for a unit tells how often each unit turns up by itself.
  std::vector<char> free(s.text.size());
  std::vector<ProbeRange> checks;
  for(const auto& entry:s.probePlan) if(const auto row=decodeProbe(entry);row.held) checks.push_back(row);
  const auto done=[&](int start,int length=1) {
    ++completed_;
    if(s.drill || targeted(start) || std::any_of(checks.begin(),checks.end(),
        [&](const auto& e){return e.start<=start && start<e.end;})) return;
    ++freeDone_;
    std::fill_n(free.begin()+start,length,char{1});
  };
  if(s.track=="en" || s.track=="keys") {
    int start=0;
    for(int j=0;j<std::min(s.pos,static_cast<int>(s.text.size()));++j) {
      if(charAt(s.text,j)==' ') start=j+1;
      else if(j+1==static_cast<int>(s.text.size()) || charAt(s.text,j+1)==' ') done(start,j+1-start);
    }
  } else if(!s.units.empty()) {
    for(const auto& raw:s.units) {
      const auto u=decodeUnit(raw);
      if(u.start>=0 && u.length>0 && static_cast<std::size_t>(u.start)+static_cast<std::size_t>(u.length)<=s.text.size() &&
         u.start+u.length<=s.pos) done(u.start,u.length);
    }
  } else for(int j=0;j<completedUnits(s);++j) done(j);
  std::vector<PreparedUnit> units;
  std::vector<int> index(s.text.size(),-1);
  if (v3::capabilities(s.track).isChinese) for (auto& entry:s.units) {
    auto u=decodeUnit(entry);
    if (u.start>=0 && u.length>0 && static_cast<std::size_t>(u.start)+static_cast<std::size_t>(u.length)<=index.size())
      std::fill_n(index.begin()+u.start,u.length,static_cast<int>(units.size()));
    units.push_back(std::move(u));
  }
  auto& round=lastRound_;
  round.clear();
  const auto focused=[&](const std::string& id){return std::find(s.focus.begin(),s.focus.end(),id)!=s.focus.end();};
  // Drills and the focus inside targeted text would drag the pools towards the weak keys.
  const auto pool=[&](const std::vector<ContextPool>& context,char t,double y,bool error,bool aimed) {
    if(aimed || t<=' ') return;
    for(const auto& c:context) {
      add(pools_,c.id,h.keystrokes,y,error);
      add(pools_,c.id+'|'+t,h.keystrokes,y,error);
    }
  };
  const auto place=[&](int p) {
    const char t=charAt(s.text,p),a=charAt(s.text,p-1);
    const auto i=index[static_cast<std::size_t>(p)];
    const auto* u=i<0?nullptr:&units[static_cast<std::size_t>(i)];
    const auto* prev=i<=0?nullptr:u-1;
    Observation o;
    o.k=h.keystrokes;
    o.p=p;
    o.t=t;
    o.unit=i;
    o.first=code?p==0 || a=='\n':a==' ' || (u && u->start==p && (!prev || prev->word!=u->word)) || !d.contains(a);
    o.start=o.first || a==' ';
    o.ids=channelsAt(s.track,s.text,p,u);
    o.hit=focused(std::string(1,t)) || std::any_of(o.ids.begin(),o.ids.end(),focused);
    o.aimed=s.drill || (targeted(p) && o.hit);
    o.context=contextOf(s.track,s.layout,a,t,o.first,u && u->start==p);
    return o;
  };
  int dirty=-2,swap=-2;
  std::optional<FirstTryPositions> positions;
  for (const auto& e:s.events) {
    const int p=e.pos;
    const double lat=e.latMs.value_or(0);
    if (e.isBackspace) {dirty=p;continue;}
    if (!e.firstTry) {
      if (e.ok && dirty==p && lat>0) ++recovery_[static_cast<std::size_t>(std::min(3000.,std::round(lat)))];
      continue;
    }
    const char t=charAt(s.text,p);
    if (!d.contains(t)) continue;
    const char a=charAt(s.text,p-1);
    ++h.keystrokes;
    const auto i=index[static_cast<std::size_t>(p)];
    const auto* u=i<0?nullptr:&units[static_cast<std::size_t>(i)];
    const auto* prev=i<=0?nullptr:u-1;
    auto o=place(p);
    const double y=e.ok && lat>0 && dirty!=p-1 && dirty!=p && p>0?logLatency(lat):0;
    bool error=swap==p;
    if(code) {
      error=!e.ok;
      const auto side=e.shift.value_or(ShiftSide::Unknown);
      if(side!=ShiftSide::Unknown && physical(t)!=t) {
        o.ids.push_back(side==ShiftSide::L?"shift:L":"shift:R");
        if(sameHandShift(t,side,s.layout)) {
          ++codeErrors_["same_hand_shift"];
          o.ids.push_back("shift:same_hand");
        }
      }
      auto kind=classifyCodeError(t,e.typed);
      if(!kind.empty()) ++codeErrors_[kind];
      if(!e.ok) dirty=p;
    } else if (!e.ok) {
      dirty=p;
      auto diag=diagnosis(s,e,u,prev?std::string_view(prev->syllable):std::string_view{});
      if (diag.phonetic!=PhoneticErrorKind::None)
        ++phonetic_.counts[std::string(phoneticErrorKindToString(diag.phonetic))];
      if (shouldCountAsSwap(diag,d.contains(charAt(s.text,p+1)))) {
        swap=p+1;
        if (!positions) positions.emplace(s);
        if (!positions->seen.contains(swap)) {
          auto next=place(swap);
          pool(next.context,next.t,0,true,next.aimed);
          next.ids={std::string(1,next.t),{t,next.t}};
          next.error=next.wrong=true;
          next.unit=-1;
          round.push_back(std::move(next));
        }
      }
      else error=true;
    }
    if(!code) {
      // A pair needs both keys. The first key of a word forms one with the space.
      const std::string pair{o.first?' ':a,t};
      if(std::find(o.ids.begin(),o.ids.end(),pair)==o.ids.end()) o.ids.push_back(pair);
    }
    if(free[static_cast<std::size_t>(p)]) for(const auto& id:o.ids) ++free_[id];
    pool(o.context,t,y,error,o.aimed);
    if (y>0 && !o.first && !o.aimed && t>' ' && a!=' ')
      ++lat_[static_cast<std::size_t>(std::clamp(std::round(lat),20.,2000.))];
    o.y=y;
    o.error=error;
    o.wrong=!e.ok;
    round.push_back(std::move(o));
  }
  // Judge the round once its own pools are complete. The first round has nothing earlier to lean on.
  std::unordered_map<std::string,Base> cache;
  const double median=logLatency(medianLatency());
  // On a fast or slow day every key moves together. That shift says nothing about a single key.
  // The focus is slow for reasons of its own, and Space and Enter have no pool, so neither tells the day.
  double moved=0;
  int steady=0;
  for(auto& o:round) {
    const auto [it,fresh]=cache.try_emplace(o.context.front().id+'|'+o.t);
    if(fresh) {
      expect(o,median);
      it->second={o.mu,o.rate};
    }
    o.mu=it->second.mu;
    o.rate=it->second.p;
    if(o.y>0 && !o.aimed && !o.hit && !o.start && o.t>' ') {
      moved+=o.y-o.mu;
      ++steady;
    }
  }
  const double shift=steady>=15?moved/(steady+10):0;
  for(auto& o:round) {
    o.mu+=shift;
    for(const auto& id:o.ids) add(raw_,id,o.k,o.y,id.size()>2?o.wrong:o.error,o.mu,o.rate);
  }
  return true;
}
double EngineV3::errorCost() const {
  if(std::accumulate(recovery_.begin(),recovery_.end(),std::int64_t{})<5) return 450;
  return std::min(1200.,std::max(150.,medianBin(recovery_,450)-medianLatency()));
}
double EngineV3::frequency(const std::string& id) const {
  if(!completed_) return 0;
  if(scope_.track=="keys") return 4.5/26;
  if(reference_) if(auto it=reference_->find(id);it!=reference_->end()) return it->second;
  const auto it=free_.find(id);
  return ((it==free_.end()?0:it->second)+.5)/(freeDone_+1);
}
ImpactV3 EngineV3::impact() const {
  ImpactV3 out;
  out.phonetic=phonetic_;
  auto& h=out.health=health_;
  h.medIn=medianLatency();
  h.errCost=errorCost();
  const auto common=baseline(read(pools_,"global"),{logLatency(h.medIn),0},1,1);
  const auto judge=[&](const std::string& id) {
    const auto m=read(raw_,id);
    auto& u=out.units[id]=reason(m,common,h,id.size()==1,id.starts_with("syl:")?12:kLatSmoothingK);
    if (id.starts_with("final:"))
      out.mastery.levels[id]=m.latW<4?0:u.predicted>1.5*h.medIn?1:u.predicted>1.15*h.medIn?2:3;
    u.rawAttempts=m.freshCount;
    u.hasSamples=u.attempts>0;
    // The lower bound decides whether a unit is weak. The estimate then says how much it costs, so a
    // unit does not rise in the ranking just because it was practised more.
    u.savedSecPerK=(u.excessLowMs>=kMinExcessLowMs?unitExcess(u):u.excessLowMs)*frequency(id);
  };
  if (scope_.track=="zh-quanpin") for (std::size_t i=0;i<kQuanpinDimCount;++i) judge("dim:"+std::to_string(i));
  for (const auto& [id,raw]:raw_) judge(id);
  out.scope=scope_;
  out.codeErrors=codeErrors_;
  return out;
}
ImpactV3 computeImpactV3(std::span<const SessionRecord> sessions,ScopeKey scope) {
  EngineV3 engine(std::move(scope));
  for (auto& s:sessions) engine.append(s);
  return engine.impact();
}
}

namespace weakkey::core {
ProbeRange decodeProbe(const ProbePlanEntry& entry) {
  const auto obj=storage::json::parse(entry.json,{},true);
  const auto* held=obj.find("holdout");
  const int n=indexOf(obj,"availableWords");
  const auto* key=obj.find("verifyKey");
  return {indexOf(obj,"start"),indexOf(obj,"end"),n>0?n:3,
    held && held->boolean() && *held->boolean(),key && key->string()?*key->string():std::string{}};
}
double EngineV3::medianLatency() const {return medianBin(lat_,190);}
void EngineV3::advanceClock(std::int64_t tsMs,int day) {
  health_.maxObservedDay=std::max(health_.maxObservedDay,day);
  health_.maxObservedTsMs=std::max(health_.maxObservedTsMs,tsMs);
}
}

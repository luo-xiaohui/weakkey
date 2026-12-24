#pragma once

#include "core/types.hpp"
#include "core/key_domain.hpp"

#include <array>
#include <cstdint>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace weakkey::core {

struct DetailPoint {
  std::string sessionId;
  int64_t startedAtMs = 0;
  int n = 0;
  int err = 0;
  std::optional<double> meanLatMs;
  double errRate = 0.0;
  bool operator==(const DetailPoint&) const = default;
};

struct SlowWordEntry {
  std::string word;
  double meanLatMs = 0.0;
  int n = 0;
  bool operator==(const SlowWordEntry&) const = default;
};

struct ConfusionEntry {
  char expected = '\0';
  char32_t typed = '\0';
  ErrorKind kind = ErrorKind::Other;
  int count = 0;
  bool operator==(const ConfusionEntry&) const = default;
};

struct ItemDetailReport {
  bool isLetter = true;
  std::string key;
  std::vector<DetailPoint> history;
  std::vector<std::pair<std::string, double>> topSlowBigrams; // for letter: incoming bigrams
  std::vector<std::pair<ConfusionKey, int>> topConfusions;
  std::vector<SlowWordEntry> topSlowWords;
  std::vector<ConfusionEntry> confusions;
  bool operator==(const ItemDetailReport&) const = default;
};

using ItemDetail = ItemDetailReport;

// IDs identify immutable completed sessions. Clear after replacing an existing ID.
// The English model covers one layout: a key that is weak on Dvorak says nothing about QWERTY.
// Summaries still cover every round. Without a layout all of them count.
class HistoryCache {
 public:
  explicit HistoryCache(std::optional<KeyboardLayoutId> layout = std::nullopt) : layout_(layout) {}
  void setLayout(KeyboardLayoutId layout);
  const auto& layout() const { return layout_; }
  bool covers(const SessionRecord& session) const;
  void sync(std::span<const SessionRecord> sessions);
  void clear();
  ImpactModel impact() const;
  std::shared_ptr<const ImpactModel> prefix(std::size_t end);
  int freshAttempts(std::size_t start, std::string_view key) const;
  const auto& summaries() const { return summaries_; }
  std::size_t prefixCount() const { return prefixes_.size(); }

 private:
  friend class MetricsEngine;
  struct Observation {
    double latency;  // -1 when no clean latency is available
    char from, to;
    BigramCategory category;
    bool attempt, error;
  };
  struct Features {
    bool adaptive = false;
    std::size_t eventCount = 0;
    static constexpr auto domain = v3::KeyDomain::shuangpin27();
    std::array<int, domain.size() + domain.pairCount()> fresh{};
    std::vector<Observation> observations;
    std::vector<double> recovery;
  };
  static Features extract(const SessionRecord& session);
  static ImpactModel buildImpact(std::span<const Features> features);
  std::optional<KeyboardLayoutId> layout_;
  std::vector<Features> features_;
  std::unordered_map<std::string, SessionSummary> summaries_;
  std::vector<std::string> ids_;
  std::map<std::size_t, std::shared_ptr<const ImpactModel>> prefixes_;
};

class MetricsEngine {
 public:
  static double quantileSorted(const std::vector<double>& sorted, double q);
  static std::optional<double> weightedMedian(std::vector<std::pair<double, double>> items);
  static bool isInWordTransition(char previous, char target);
  static bool isInWordTransition(std::string_view text, int pos);
  static bool isInWordTransition(const SessionRecord& session, const KeystrokeEvent& event);
  static double computeHesitationThreshold(double medianMs);

  static AggregateStats aggregate(const std::vector<SessionRecord>& sessions);
  static SessionSummary computeSummary(const SessionRecord& session);
  static ImpactModel computeImpact(std::span<const SessionRecord> sessions,
                                   std::optional<KeyboardLayoutId> layout = std::nullopt);
  static ImpactModel computeImpact(std::initializer_list<SessionRecord> sessions) {
    return computeImpact(std::span(sessions));
  }

  static std::vector<std::string> extractDrillWords(const SessionRecord& session,
                                                    const SessionSummary& summary);

  static ItemDetailReport buildItemDetail(const std::vector<SessionRecord>& sessions,
                                          bool isLetter, const std::string& key);
};

} // namespace weakkey::core

namespace weakkey::core {
struct TrackBaseStats {
  // Intervals exclude whitespace and word starts. Extras compare word starts
  // with that mean, and code symbols with non-symbols on the same code track.
  double latSum=0;
  int latN=0, firstTryN=0, firstTryErrors=0;
  std::optional<double> meanKeyLatMs, firstKeyExtraMs, symbolExtraMs;
  std::map<ConfusionKey,int> confusions;
  int shiftMissed=0, shiftExtra=0, bracketMismatch=0, other=0;
  int leftShift=0, rightShift=0, sameHandShift=0, unknownShift=0;
  std::map<char,int> sameHandBySymbol;
  PhoneticConfusionSummaryVM phonetic;
};
TrackBaseStats computeTrackBaseStats(std::span<const SessionRecord> sessions);
bool matchesWeaknessSubTab(std::string_view track,int subTabIdx,std::string_view unitId);
inline bool matchesWeaknessSubTab(v3::Track track,int idx,std::string_view id) {
  return matchesWeaknessSubTab(v3::toString(track),idx,id);
}
struct UnitRoundStats {
  int attempts=0, errors=0, latN=0;
  double latSum=0;
  std::map<ConfusionKey,int> confusions;
  std::map<std::string,int> fragments;
};
UnitRoundStats computeUnitRoundStats(const SessionRecord&,std::string_view id);
int completedUnits(const SessionRecord&);
std::vector<PreparedUnit> decodedUnits(const SessionRecord&);
std::vector<std::string> channelsAt(std::string_view track,std::string_view text,int pos,const PreparedUnit* unit);
std::vector<std::vector<std::string>> sessionChannels(const SessionRecord&);
// Letter groups and isolated decks are typed like English words, so the same error classes apply. Only their
// own pages may read them this way: the English model must never see them.
std::vector<SessionRecord> asPlainRounds(std::span<const SessionRecord> sessions);
std::map<char,RawKeyStat> heatmapV3(std::span<const SessionRecord>,const ScopeKey&);
std::map<std::string,int> zhErrorCounts(std::span<const SessionRecord>,std::string_view,std::optional<ScopeKey> scope={});
std::vector<std::string> extractZhErrorWords(std::span<const SessionRecord>,std::string_view unitKey);
std::string classifyCodeError(char target,char32_t typed);
bool sameHandShift(char target,ShiftSide side,KeyboardLayoutId layout);
bool impactBefore(const CausalReasonVM&,std::string_view,const CausalReasonVM&,std::string_view);
struct RawMoment {
  double latW=0, latW2=0, logSum=0, logSqSum=0, attempts=0, attemptW2=0, errors=0;
  std::int64_t lastK=0, freshCount=0;
  double muSum=0, rateSum=0;  // What was expected. A pool expects nothing, so it holds plain values.
};
static_assert(sizeof(RawMoment)==88);
struct ProbeRange {
  int start=-1,end=-1,available=3;
  bool held=false;
  std::string key{};
};
ProbeRange decodeProbe(const ProbePlanEntry&);
// How often each unit turns up in untargeted text, in keystrokes per completed word, syllable or character.
// It comes from the built-in material, so practising a unit cannot make it look more important.
using FrequencyTable=std::unordered_map<std::string,double>;
const FrequencyTable* referenceFrequency(const std::string& track,const std::string& schemeId);
// Lines of code have no order of importance. Words are listed by how common they are.
double materialWeight(std::string_view track,std::size_t index);
// Where a key stands decides what it is compared with. Each context names its pools from narrow to wide,
// with the shrinkage of each step for latency and errors.
struct ContextPool { std::string id; double lat,err; };
struct Observation {
  int k=0,p=0;
  char t=0;
  std::vector<std::string> ids{};
  double y=0;
  bool error=false,wrong=false,start=false,aimed=false,hit=false,first=false;
  std::vector<ContextPool> context{};
  int unit=-1;
  double mu=0,rate=0;
};
class EngineV3 {
 public:
  explicit EngineV3(ScopeKey scope={});
  bool append(const SessionRecord&);
  ImpactV3 impact() const;
  const ScopeHealthVM& health() const {return health_;}
  double medianLatency() const;
  double errorCost() const;
  // Expected keystrokes of a unit per completed word, syllable, line character or letter group.
  double frequency(const std::string& id) const;
  void advanceClock(std::int64_t tsMs,int day);
  const std::vector<Observation>& lastRound() const {return lastRound_;}
  const ScopeKey& scope() const {return scope_;}
 private:
  using Moments=std::unordered_map<std::string,RawMoment>;
  RawMoment read(const Moments& from,const std::string& id) const;
  static void add(Moments& to,const std::string& id,int k,double y,bool error,double mu=0,double rate=0);
  void expect(Observation& o,double median) const;
  ScopeKey scope_;
  ScopeHealthVM health_;
  std::array<unsigned,2001> lat_{};
  std::array<unsigned,3001> recovery_{};
  Moments raw_,pools_;
  PhoneticConfusionSummaryVM phonetic_;
  std::map<std::string,int> codeErrors_;
  int completed_=0,freeDone_=0;
  std::unordered_map<std::string,int> free_;
  const FrequencyTable* reference_=nullptr;
  std::vector<Observation> lastRound_;
};
double unitExcess(const CausalReasonVM&);
ImpactV3 computeImpactV3(std::span<const SessionRecord>,ScopeKey scope={});
}

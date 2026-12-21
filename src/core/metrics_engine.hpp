#pragma once

#include "core/types.hpp"

#include <array>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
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
class HistoryCache {
 public:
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
    // The first 26 slots are target letters, the rest are directed pairs.
    std::array<int, 26 + 26 * 26> fresh{};
    std::vector<Observation> observations;
    std::vector<double> recovery;
  };
  static Features extract(const SessionRecord& session);
  static ImpactModel buildImpact(std::span<const Features> features);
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
  static ImpactModel computeImpact(std::span<const SessionRecord> sessions);
  static ImpactModel computeImpact(std::initializer_list<SessionRecord> sessions) {
    return computeImpact(std::span(sessions));
  }

  static std::vector<std::string> extractDrillWords(const SessionRecord& session,
                                                    const SessionSummary& summary);

  static ItemDetailReport buildItemDetail(const std::vector<SessionRecord>& sessions,
                                          bool isLetter, const std::string& key);
};

} // namespace weakkey::core

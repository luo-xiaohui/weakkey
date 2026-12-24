#pragma once

#include "core/types.hpp"

#include <functional>
#include <memory>
#include <span>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace weakkey::core {

class HistoryCache;

struct GeneratorContext {
  const AppSettings& settings;
  const std::vector<SessionRecord>& sessions;
  const AggregateStats& aggregate;
  const ImpactModel& impact;
  std::mt19937& rng;
  HistoryCache* cache = nullptr;
};

struct CustomTextRequest {
  std::string text;
  bool preserveCase = true;
  bool preservePunctuation = true;
  bool normalizeWhitespace = true;
};

struct WordPiece {
  std::string word;
  char part = 'p'; // 't' target, 'p' assessment, 'e' exploration
  int wordIndex = -1;
};

// Shared sampler for practice, standard tests and reproducible calibration.
// The caller supplies independent uniform draws in [0, 1).
std::vector<WordPiece> probeWords(std::size_t amount, const ImpactModel* impact, std::size_t poolSize,
                                 std::span<int> counts, const std::function<double()>& draw,
                                 bool cold = false, Mode mode = Mode::Bigram);

// Strategy Pattern: Abstract base class for session text generation
class ISessionGenerator {
 public:
  virtual ~ISessionGenerator() = default;
  virtual Mode mode() const = 0;
  virtual GeneratedSession generate(const GeneratorContext& ctx) const = 0;

  // Moves an equal neighbour elsewhere when another place allows it.
  template <class T> static void separateAdjacent(std::vector<T>& items) {
    for (std::size_t k = 1; k < items.size(); ++k) {
      if (items[k].word != items[k - 1].word) continue;
      for (std::size_t j = 0; j < items.size(); ++j) {
        if (j == k || j == k - 1) continue;
        const auto& duplicate = items[k].word;
        const auto& candidate = items[j].word;
        const bool prevOk = j == 0 || items[j - 1].word != duplicate;
        const bool nextOk = j + 1 == items.size() || items[j + 1].word != duplicate;
        if (candidate != duplicate && (k + 1 == items.size() || candidate != items[k + 1].word) &&
            prevOk && nextOk) {
          std::swap(items[k], items[j]);
          break;
        }
      }
    }
  }
  static std::pair<std::string, std::string> buildTextAndParts(
      const std::vector<WordPiece>& items);
};

class LetterSessionGenerator final : public ISessionGenerator {
 public:
  Mode mode() const override { return Mode::Letter; }
  GeneratedSession generate(const GeneratorContext& ctx) const override;
};

class BigramSessionGenerator final : public ISessionGenerator {
 public:
  Mode mode() const override { return Mode::Bigram; }
  GeneratedSession generate(const GeneratorContext& ctx) const override;
};

class StandardTestGenerator final : public ISessionGenerator {
 public:
  Mode mode() const override { return Mode::Test; }
  GeneratedSession generate(const GeneratorContext& ctx) const override;
};

class DrillSessionGenerator final : public ISessionGenerator {
 public:
  DrillSessionGenerator(SessionRecord sourceRecord, SessionSummary sourceSummary,
                        Mode drillMode = Mode::Letter);
  Mode mode() const override { return drillMode_; }
  GeneratedSession generate(const GeneratorContext& ctx) const override;

 private:
  SessionRecord sourceRecord_;
  SessionSummary sourceSummary_;
  Mode drillMode_ = Mode::Letter;
};

// Factory helper returning polymorphic strategy instance
std::unique_ptr<ISessionGenerator> createSessionGenerator(Mode mode, CustomTextRequest request = {});

} // namespace weakkey::core

#include "core/zh_word_bank.hpp"
#include "core/wordlist_codec.hpp"
namespace weakkey::core {
struct GenerationV3 {
  ScopeKey scope{};
  std::uint32_t seed=1;
  int count=40;

  const ImpactV3* impact=nullptr;
  Mode mode=Mode::Letter;
  std::vector<std::string> focus{},drillWords{};
  std::map<std::string,FocusCapsuleVM> states{};
  std::string strength="standard";
  // The first rounds only measure. Unset means the history in `impact` decides.
  std::optional<bool> cold{};
};
PreparedText prepareCodeText(std::string_view text,bool autoSkipIndent=false);
GeneratedSession generateDrillV3(const SessionRecord&,const SessionSummary&);
PreparedText prepareText(std::span<const ZhWordEntry> words,std::string_view schemeId="none");
// The codec belongs to weakkey_storage. Only clients using installed banks
// instantiate this adapter. The core library consumes decoded data only.
struct BankDataV3 {
  const WordBankRecord& record;
  EffectiveFrequencyResult effective;
  std::string tsv;
};
GeneratedSession generateV3(const GenerationV3& request, const BankDataV3* bank=nullptr);
inline GeneratedSession generateV3(const GenerationV3& request,const WordBankRecord& record) {
  try {
    const BankDataV3 bank{record,computeEffectiveFrequencies(record),exportWordBankTsv(record)};
    return generateV3(request,&bank);
  } catch(const std::exception&) {
    auto clean=request;
    clean.scope.partitionId.clear();
    clean.states.clear();
    clean.impact=nullptr;
    auto fallback=generateV3(clean);
    fallback.warning="invalid_bank";
    fallback.skippedWords=static_cast<int>(record.entries.size());
    return fallback;
  }
}
}

namespace weakkey::core {
class TrainingEngineV3;
// English affixes and roots: each one alone, then in words, then a mix of all of them.
GeneratedSession generateAffixRound(std::uint32_t seed,int count,const ImpactModel* impact=nullptr,
                                    std::span<const SessionRecord> sessions={});
struct AffixStat { double latSum=0; int latN=0,err=0,n=0; };
// How the affixes of a round went: time per key and mistakes inside each of them, in practice order.
std::vector<std::pair<std::string,AffixStat>> affixStats(const SessionRecord& record);
GeneratedSession nextSessionV3(const TrainingEngineV3&,GenerationV3 request,const BankDataV3* bank=nullptr);
}

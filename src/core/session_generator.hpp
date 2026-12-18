#pragma once

#include "core/types.hpp"

#include <memory>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace weakkey::core {

struct GeneratorContext {
  const AppSettings& settings;
  const std::vector<SessionRecord>& sessions;
  const AggregateStats& aggregate;
  const ImpactModel& impact;
  std::mt19937& rng;
};

struct WordPiece {
  std::string word;
  char part = 'p'; // 't' or 'p'
  int wordIndex = -1;
};

// Strategy Pattern: Abstract base class for session text generation
class ISessionGenerator {
 public:
  virtual ~ISessionGenerator() = default;
  virtual Mode mode() const = 0;
  virtual GeneratedSession generate(const GeneratorContext& ctx) const = 0;

  static void separateAdjacent(std::vector<WordPiece>& items);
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
std::unique_ptr<ISessionGenerator> createSessionGenerator(Mode mode);

} // namespace weakkey::core

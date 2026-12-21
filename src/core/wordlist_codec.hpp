#pragma once

#include "core/types.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace weakkey::core {

inline constexpr std::size_t kMaxWordlistBytes = 5u * 1024u * 1024u;
inline constexpr std::size_t kMaxWordlistEntries = 50000u;
inline constexpr std::size_t kMaxEntryCodepoints = 64u;
inline constexpr int kWordlistFormatVersion = 1;
inline constexpr int kWordlistNormalizerVersion = 1;
inline constexpr int kWordlistTokenizerVersion = 1;
inline constexpr double kShrinkageTau = 5000.0;
inline constexpr double kZeroOccurrenceFloorFreq = 0.05;

enum class WordlistFormat {
  Unknown,
  WeakkeyPackJson,
  QwertyLearnerJson,
  WeakkeyTsv,
  AnkiText,
  Csv,
  Txt
};

enum class ExportFormat {
  Tsv,
  CsvBom,
  PackJson
};

std::string_view toString(WordlistFormat format) noexcept;
std::string_view toString(ExportFormat format) noexcept;

struct ParseOptions {
  std::string name;
  std::string bankId;
  std::string overrideLang; // "", "en", or "zh"
  std::string overrideKind; // "", "list", or "corpus"
  std::string freqMode;     // "", "general", "auto", or "bank_only"
  bool sandbox = false;
  std::int64_t createdAtMs = 0;
  // Polyphone overrides: keys may be "<word>@<charIndex>", "<entryIndex>:<charIndex>", or "<utf8Char>".
  std::unordered_map<std::string, std::string> polyphoneOverrides;
};

struct SkippedLineReason {
  std::size_t lineNo = 0; // 1-based line number
  std::string reason;
  bool operator==(const SkippedLineReason&) const = default;
};

struct AmbiguousPolyphoneItem {
  std::size_t entryIndex = 0;
  std::string word;
  std::size_t charIndex = 0;
  int occurrenceCount = 1;
  std::string recommendedPinyin;
  std::vector<std::string> candidates;
  bool operator==(const AmbiguousPolyphoneItem&) const = default;
};

struct UnmappedLineItem {
  std::size_t lineNo = 0;
  std::size_t entryIndex = 0;
  std::string word;
  std::vector<std::size_t> unmappedCharIndices;
  bool operator==(const UnmappedLineItem&) const = default;
};

struct WordlistPreview {
  WordlistFormat detectedFormat = WordlistFormat::Unknown;
  std::size_t totalLines = 0;
  std::size_t validEntries = 0;
  std::size_t deduplicatedCount = 0;
  std::size_t skippedCount = 0;
  std::vector<SkippedLineReason> skippedReasons;
  std::vector<AmbiguousPolyphoneItem> ambiguousItems;
  std::vector<UnmappedLineItem> unmappedLines;
  double coverageRatio = 0.0;
  std::string detectedLang = "en";
  std::string detectedKind = "list";
  bool hasExplicitWeights = false;
  std::size_t estimatedBytes = 0;
  std::string bankHash;
  std::string error;
  WordBankRecord wordBankRecord;
};

struct FrequencyProvenance {
  std::string sourceName;
  int tokenCount = 0;
  double shrinkagePct = 0.0;
  std::string effectiveMode = "general";
  bool bankOnlyAllowed = false;
  bool operator==(const FrequencyProvenance&) const = default;
};

struct EffectiveFrequencyResult {
  std::map<std::string, double> frequencies;
  FrequencyProvenance provenance;
  double lambda = 0.0;
};

struct CanonicalHashEntry {
  std::string text;
  std::string normalizedReading;
  double count = 1.0;
};

// Pure C++ SHA-256 hex digest (64 lowercase hex characters).
std::string sha256Hex(std::string_view input);

// Deterministic bankHash = "sha256:<64-hex>" per frozen v3 specification.
std::string computeWordBankHash(
    int formatVersion,
    std::string_view lang,
    std::string_view kind,
    int normalizerVersion,
    int tokenizerVersion,
    const std::vector<CanonicalHashEntry>& entries);

// Normalize pinyin string (lowercase, u-umlaut -> v, strip tone marks/digits, split space/apostrophe).
std::string normalizePinyinReading(std::string_view raw);

// Unified preprocessing + 6-format sniffing + offline FMM annotation + KPI preview.
WordlistPreview parseWordlistPreview(std::string_view rawInput, const ParseOptions& options = {});

// Frequency derivation with tau = 5000 shrinkage and unweighted-list guardrails.
EffectiveFrequencyResult computeEffectiveFrequencies(
    const WordBankRecord& bank,
    std::string_view requestedMode = {},
    std::optional<bool> hasExplicitWeightsOverride = std::nullopt);

// Export word bank as WeakKey TSV with `#! weakkey-wordlist 1` header.
std::string exportWordBankTsv(const WordBankRecord& bank);

// Export word bank as UTF-8 BOM CSV with RFC 4180 escaping and Excel formula-injection protection.
std::string exportWordBankCsvBom(const WordBankRecord& bank);

// Export word bank as `.wkpack.json`.
std::string exportWordBankPackJson(const WordBankRecord& bank);

// Export built-in English (~3,300 words) or Chinese (~3,000 words) bank as an editable template.
std::string exportBuiltinTemplate(std::string_view lang, ExportFormat format);

} // namespace weakkey::core

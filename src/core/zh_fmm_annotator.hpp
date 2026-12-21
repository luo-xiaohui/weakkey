// AUTO-GENERATED from spec/zh-{char-default,polyphone-alts,polyphone-phrases} via scripts/generate-zh-assets.mjs -- DO NOT EDIT DIRECTLY
#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace weakkey::core {

struct ZhAmbiguousPosition {
  std::size_t index = 0;
  std::string character;
  std::string defaultSyllable;
  std::vector<std::string> candidates;
};

struct ZhFmmAnnotation {
  std::vector<std::string> syllables;
  std::vector<ZhAmbiguousPosition> ambiguousPositions;
  std::vector<std::size_t> unmappedPositions;
};

class ZhFmmAnnotator {
 public:
  static constexpr std::size_t kMaxPhraseLength = 4;

  static const ZhFmmAnnotator& instance();

  std::optional<std::string> defaultPinyin(char32_t cp) const;
  std::optional<std::string> defaultPinyin(const std::string& ch) const;

  bool isPolyphone(char32_t cp) const;
  bool isPolyphone(const std::string& ch) const;

  std::vector<std::string> getCandidates(char32_t cp) const;
  std::vector<std::string> getCandidates(const std::string& ch) const;

  std::optional<std::vector<std::string>> lookupPhrase(const std::string& phrase) const;

  ZhFmmAnnotation annotate(const std::string& utf8Text) const;

  std::size_t charDefaultCount() const { return charDefault_.size(); }
  std::size_t polyphoneCharCount() const { return polyAlts_.size(); }
  std::size_t polyphonePhraseCount() const { return phraseMap_.size(); }

 private:
  ZhFmmAnnotator();

  std::unordered_map<char32_t, std::string> charDefault_;
  std::unordered_map<char32_t, std::vector<std::string>> polyAlts_;
  std::unordered_map<std::u32string, std::vector<std::string>> phraseMap_;
};

} // namespace weakkey::core

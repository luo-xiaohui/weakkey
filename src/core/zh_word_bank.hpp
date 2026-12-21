// AUTO-GENERATED from spec/zh-word-bank.tsv via scripts/generate-zh-assets.mjs -- DO NOT EDIT DIRECTLY
#pragma once

#include <cstddef>
#include <string>
#include <unordered_map>
#include <vector>

namespace weakkey::core {

struct ZhWordEntry {
  std::string word;
  std::string pinyin;
  std::vector<std::string> syllables;
  bool holdout = false;
};

class ZhWordBank {
 public:
  static constexpr std::size_t kZhCoreWordCount = 1055;
  static constexpr std::size_t kZhTestWordCount = 360;

  static const ZhWordBank& instance();

  const std::vector<ZhWordEntry>& entries() const { return entries_; }
  const ZhWordEntry* find(const std::string& word) const;
  const std::vector<int>& wordsForSyllable(const std::string& syllable) const;
  const std::vector<int>& wordsForInitial(const std::string& initial) const;
  const std::vector<int>& wordsForFinal(const std::string& finalKey) const;
  double wordFreqWeight(int index) const;

  bool isHoldoutIndex(std::size_t index) const;
  static bool isHoldoutWord(const std::string& word);

 private:
  ZhWordBank();

  std::vector<ZhWordEntry> entries_;
  std::unordered_map<std::string, int> wordToIndex_;
  std::unordered_map<std::string, std::vector<int>> syllableIndex_;
  std::unordered_map<std::string, std::vector<int>> initialIndex_;
  std::unordered_map<std::string, std::vector<int>> finalIndex_;
  static const std::vector<int> kEmptyIndices;
};

} // namespace weakkey::core

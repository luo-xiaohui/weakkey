#pragma once

#include <string>
#include <unordered_map>
#include <vector>

namespace weakkey::core {

class WordBank {
 public:
  static constexpr std::size_t kCoreWordCount = 1055;
  static const WordBank& instance();

  const std::vector<std::string>& words() const { return words_; }
  const std::vector<int>& wordsForLetter(char c) const;
  const std::vector<int>& wordsForBigram(const std::string& bigram) const;
  double bigramFrequency(const std::string& bigram) const;
  double wordFreqWeight(int index) const;

 private:
  WordBank();

  std::vector<std::string> words_;
  std::unordered_map<char, std::vector<int>> letterIndex_;
  std::unordered_map<std::string, std::vector<int>> bigramIndex_;
  std::unordered_map<std::string, double> bigramFreq_;
  static const std::vector<int> kEmptyIndices;
};

} // namespace weakkey::core

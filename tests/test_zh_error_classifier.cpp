#include "core/zh_error_classifier.hpp"
#include "storage/mini_json.hpp"

#include <array>
#include <cmath>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace weakkey::core;
namespace j = weakkey::storage::json;

namespace {

std::string readFileText(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) throw std::runtime_error("Cannot open fixture: " + path);
  std::ostringstream oss;
  oss << in.rdbuf();
  return oss.str();
}

const std::string& reqStr(const j::Value& obj, std::string_view key) {
  const auto* v = obj.find(key);
  if (!v || !v->string()) throw std::runtime_error("Missing string: " + std::string(key));
  return *v->string();
}

int reqInt(const j::Value& obj, std::string_view key) {
  const auto* v = obj.find(key);
  if (!v || !v->isNumber()) throw std::runtime_error("Missing number: " + std::string(key));
  return static_cast<int>(v->number());
}

KeyboardLayoutId parseLayout(const std::string& s) {
  if (s == "colemak") return KeyboardLayoutId::Colemak;
  if (s == "colemak-dh" || s == "colemak_dh") return KeyboardLayoutId::ColemakDh;
  if (s == "dvorak") return KeyboardLayoutId::Dvorak;
  return KeyboardLayoutId::QwertyUs;
}

char32_t firstScalar(const std::string& s) {
  if (s.empty()) return U'\0';
  return static_cast<char32_t>(static_cast<unsigned char>(s[0]));
}

}  // namespace

int main(int argc, char** argv) {
  const bool dumpMode = (argc > 1 && std::string_view(argv[1]) == "--dump");
  const std::string fixturePath =
      std::string(WEAKKEY_SOURCE_DIR) + "/tests/fixtures/zh_phonetic_errors_1000.json";
  const j::Value root = j::parse(readFileText(fixturePath));
  const auto* samplesVal = root.find("samples");
  if (!samplesVal || !samplesVal->array()) {
    std::cerr << "Missing samples array\n";
    return 1;
  }
  const auto& samples = *samplesVal->array();
  if (samples.size() != 1000) {
    std::cerr << "Expected 1000 samples, got " << samples.size() << "\n";
    return 1;
  }

  constexpr std::size_t kClasses = 8;
  std::array<int, kClasses> tp{}, fp{}, fn{};
  int totalCorrect = 0;
  int posTotal = 0, posPred = 0, posTrue = 0;
  int negTotal = 0, negRejected = 0;
  int zhiChecked = 0, nasalDropChecked = 0;

  for (const auto& item : samples) {
    ZhErrorContext ctx;
    const std::string& text = reqStr(item, "text");
    const std::string& typedStr = reqStr(item, "typed");
    const std::string& layoutStr = reqStr(item, "layout");
    const std::string& schemeStr = reqStr(item, "scheme");
    const std::string& syllable = reqStr(item, "syllable");
    const std::string& prevSyllable = reqStr(item, "prevSyllable");
    const std::string& expectedStr = reqStr(item, "expectedPhonetic");
    const std::string& category = reqStr(item, "category");
    const std::string& id = reqStr(item, "id");

    ctx.text = text;
    ctx.pos = reqInt(item, "pos");
    ctx.typed = firstScalar(typedStr);
    ctx.layout = parseLayout(layoutStr);
    ctx.scheme = weakkey::v3::parseSchemeId(schemeStr).value_or(weakkey::v3::SchemeId::None);
    ctx.syllable = syllable;
    ctx.unitStart = reqInt(item, "unitStart");
    ctx.unitLength = reqInt(item, "unitLength");
    ctx.prevSyllable = prevSyllable;

    const ErrorDiagnosis diag = classifyZhError(ctx);
    const PhoneticErrorKind expected =
        parsePhoneticErrorKind(expectedStr).value_or(PhoneticErrorKind::None);

    if (dumpMode) {
      std::cout << id << "\t"
                << static_cast<int>(diag.physical) << "\t"
                << phoneticErrorKindToString(diag.phonetic) << "\t"
                << (diag.suppressSwap ? 1 : 0) << "\t"
                << static_cast<int>(diag.interferingSchemeMask) << "\n";
    }

    const auto predIdx = static_cast<std::size_t>(diag.phonetic);
    const auto expIdx = static_cast<std::size_t>(expected);
    if (predIdx == expIdx) {
      ++totalCorrect;
      ++tp[expIdx];
    } else {
      ++fp[predIdx];
      ++fn[expIdx];
    }

    if (expected == PhoneticErrorKind::None) {
      ++negTotal;
      if (diag.phonetic == PhoneticErrorKind::None) ++negRejected;
    } else {
      ++posTotal;
      if (diag.phonetic == expected) ++posTrue;
    }
    if (diag.phonetic != PhoneticErrorKind::None) ++posPred;

    if (category == "flat_retroflex_qp_drop_h") {
      ++zhiChecked;
      if (!diag.suppressSwap || diag.physical != ErrorKind::Ahead ||
          shouldCountAsSwap(diag, true)) {
        std::cerr << "Swap suppression failed on " << id << "\n";
        return 1;
      }
    }
    if (category == "front_back_nasal_qp_drop_g" && diag.physical == ErrorKind::Ahead) {
      ++nasalDropChecked;
      if (!diag.suppressSwap || shouldCountAsSwap(diag, true)) {
        std::cerr << "Nasal drop swap suppression failed on " << id << "\n";
        return 1;
      }
    }
  }

  const double precision = posPred > 0 ? static_cast<double>(posTrue) / posPred : 0.0;
  const double recall = posTotal > 0 ? static_cast<double>(posTrue) / posTotal : 0.0;
  const double negRejectRate = negTotal > 0 ? static_cast<double>(negRejected) / negTotal : 0.0;
  double f1Sum = 0.0;
  int activeClasses = 0;
  for (std::size_t c = 1; c < kClasses; ++c) {
    if (tp[c] + fn[c] == 0) continue;
    const double p = (tp[c] + fp[c]) > 0 ? static_cast<double>(tp[c]) / (tp[c] + fp[c]) : 0.0;
    const double r = static_cast<double>(tp[c]) / (tp[c] + fn[c]);
    const double f1 = (p + r) > 0.0 ? (2.0 * p * r / (p + r)) : 0.0;
    f1Sum += f1;
    ++activeClasses;
  }
  const double macroF1 = activeClasses > 0 ? f1Sum / activeClasses : 0.0;

  if (!dumpMode) {
    std::cout << "zh_error_classifier 1000-sample validation: "
              << "acc=" << totalCorrect << "/1000"
              << ", precision=" << (precision * 100.0) << "%"
              << ", recall=" << (recall * 100.0) << "%"
              << ", macroF1=" << (macroF1 * 100.0) << "%"
              << ", negReject=" << (negRejectRate * 100.0) << "%"
              << ", zhiSwapSuppressed=" << zhiChecked
              << ", nasalDropSwapSuppressed=" << nasalDropChecked << "\n";
  }

  if (precision < 0.95 || recall < 0.85 || macroF1 < 0.93 || negRejectRate < 0.95 ||
      zhiChecked == 0 || nasalDropChecked == 0) {
    std::cerr << "Validation gate failed!\n";
    return 1;
  }
  return 0;
}

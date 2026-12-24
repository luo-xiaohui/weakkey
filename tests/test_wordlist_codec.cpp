#include "core/wordlist_codec.hpp"

#include "core/word_bank.hpp"
#include "core/session_generator.hpp"
#include "core/zh_word_bank.hpp"
#include "storage/mini_json.hpp"

#include <cmath>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace weakkey::core;

void require(bool cond, const std::string& msg) {
  if (!cond) {
    throw std::runtime_error("TEST FAILED: " + msg);
  }
}

bool approxEqual(double a, double b, double eps = 1e-6) {
  return std::fabs(a - b) <= eps;
}

void testSha256AndBankHash() {
  require(sha256Hex("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
          "sha256 empty string mismatch");
  require(sha256Hex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
          "sha256 abc mismatch");

  // Order-independent deterministic bankHash.
  const auto p1 = parseWordlistPreview("banana\napple\ncherry\n");
  const auto p2 = parseWordlistPreview("cherry\nbanana\napple\n");
  require(p1.bankHash.starts_with("sha256:"), "bankHash must have sha256: prefix");
  require(p1.bankHash.size() == 71u, "bankHash must be 71 chars");
  require(p1.bankHash == p2.bankHash, "bankHash must be order-independent");

  // Verify exact canonical preimage.
  const std::string expectedCanonical =
      "1|en|list|1|1\n"
      "5|apple||1\n"
      "6|banana||1\n"
      "6|cherry||1\n";
  require(p1.bankHash == "sha256:" + sha256Hex(expectedCanonical),
          "bankHash must match canonical preimage byte-for-byte");

  // Kind override changes hash.
  ParseOptions optCorpus;
  optCorpus.overrideKind = "corpus";
  const auto p3 = parseWordlistPreview("banana\napple\ncherry\n", optCorpus);
  require(p3.bankHash != p1.bankHash, "bankHash must change when kind changes");
}

void testPreprocessingAndGuards() {
  // BOM + CRLF + CR + zero-width chars + full-width space + control chars.
  std::string raw = "\xef\xbb\xbf";
  raw += "al\xe2\x80\x8bpha\r\n";         // U+200B inside word -> "alpha"
  raw += "be\xef\xbb\xbfta\r";            // U+FEFF inside word -> "beta"
  raw += "\xe3\x80\x80gamma\x07\xe3\x80\x80\n"; // U+3000 full-width space + BEL control char -> "gamma"
  raw += std::string(70, 'a') + "\n";     // > 64 codepoints -> skipped

  const auto p = parseWordlistPreview(raw);
  require(p.error.empty(), "preprocessed input should have no top-level error");
  require(p.validEntries == 3u, "should parse 3 valid entries after preprocessing");
  require(p.skippedCount == 1u, "should skip 1 entry exceeding 64 codepoints");
  require(!p.skippedReasons.empty() && p.skippedReasons[0].reason == "exceeds_max_codepoints",
          "skip reason should be exceeds_max_codepoints");

  // > 5 MiB input rejected.
  std::string huge(kMaxWordlistBytes + 1u, 'a');
  const auto pHuge = parseWordlistPreview(huge);
  require(!pHuge.error.empty(), "input > 5 MiB must be rejected");
  require(pHuge.validEntries == 0u, "rejected huge input must have 0 valid entries");
}

void testFormat1WeakkeyPackJson() {
  const std::string json = R"({
    "format": "weakkey-pack",
    "version": 1,
    "meta": {
      "name": "Medical ZH",
      "lang": "zh",
      "kind": "corpus"
    },
    "entries": [
      { "text": "旅游", "pinyin": "lü3 you2", "weight": 12, "note": "travel" },
      { "text": "西安", "pinyin": "xi'an", "weight": 5, "note": "city" }
    ]
  })";
  const auto p = parseWordlistPreview(json);
  require(p.detectedFormat == WordlistFormat::WeakkeyPackJson, "should detect wkpack_json");
  require(p.detectedLang == "zh", "should detect zh");
  require(p.detectedKind == "corpus", "should detect corpus");
  require(p.wordBankRecord.name == "Medical ZH", "should read meta.name");
  require(p.validEntries == 2u, "should parse 2 entries");
  require(p.ambiguousItems.empty(), "pre-annotated pinyin should have 0 ambiguous items");
  require(p.hasExplicitWeights, "differing weights 12 and 5 should set hasExplicitWeights");

  const auto e0 = weakkey::storage::json::parse(p.wordBankRecord.entries[0].json);
  require(*e0.find("pinyin")->string() == "lv you", "u-umlaut and tone digits must normalize to lv you");
  const auto e1 = weakkey::storage::json::parse(p.wordBankRecord.entries[1].json);
  require(*e1.find("pinyin")->string() == "xi an", "apostrophe pinyin must normalize to xi an");
}

void testFormat2QwertyLearnerJson() {
  // Even with >= 80 tokens and high repetition, Qwerty Learner JSON forces kind = "list".
  std::ostringstream oss;
  oss << "[";
  for (int i = 0; i < 100; ++i) {
    if (i > 0) oss << ",";
    const std::string word = (i % 5 == 0) ? "Algorithm" : (i % 5 == 1) ? "Compiler" : (i % 5 == 2) ? "Kernel" : (i % 5 == 3) ? "Memory" : "Thread";
    oss << "{\"name\":\"" << word << "\",\"trans\":[\"term meaning " << (i % 5) << "\",\"alt\"]}";
  }
  oss << "]";
  const auto p = parseWordlistPreview(oss.str());
  require(p.detectedFormat == WordlistFormat::QwertyLearnerJson, "should detect qwerty_learner_json");
  require(p.detectedLang == "en", "should detect en");
  require(p.detectedKind == "list", "qwerty learner JSON must force kind=list");
  require(p.validEntries == 5u, "should deduplicate to 5 unique words");
  require(p.deduplicatedCount == 95u, "should count 95 deduplicated occurrences");

  const auto e0 = weakkey::storage::json::parse(p.wordBankRecord.entries[0].json);
  require(*e0.find("text")->string() == "algorithm", "name must be lowercased");
  require(*e0.find("note")->string() == "term meaning 0", "trans[0] must be stored as note");
}

void testFormat3WeakkeyTsv() {
  const std::string tsv =
      "#! weakkey-wordlist 1\n"
      "# name: Custom ZH TSV\n"
      "# lang: zh\n"
      "# kind: list\n"
      "# columns: word,pinyin,weight,note\n"
      "# version: 2\n"
      "绿色\tLÜ4 SE4\t1\tgreen\n"
      "女儿\tnv3'er2\t1\tdaughter\n";
  const auto p = parseWordlistPreview(tsv);
  require(p.detectedFormat == WordlistFormat::WeakkeyTsv, "should detect weakkey_tsv");
  require(p.wordBankRecord.name == "Custom ZH TSV", "should parse header name");
  require(p.wordBankRecord.revision == 2, "should parse header version");
  require(p.validEntries == 2u, "should parse 2 entries");
  const auto e0 = weakkey::storage::json::parse(p.wordBankRecord.entries[0].json);
  require(*e0.find("pinyin")->string() == "lv se", "LÜ4 SE4 must normalize to lv se");
  const auto e1 = weakkey::storage::json::parse(p.wordBankRecord.entries[1].json);
  require(*e1.find("pinyin")->string() == "nv er", "nv3'er2 must normalize to nv er");
}

void testFormat4AnkiText() {
  const std::string anki =
      "#separator:tab\n"
      "#html:true\n"
      "<b>ubiquitous</b>[sound:ubiq.mp3]\t<div>present &amp; everywhere<br>common</div>\n"
      "<i>ephemeral</i>\tshort-lived&nbsp;moment[SOUND:eph.ogg]\n";
  const auto p = parseWordlistPreview(anki);
  require(p.detectedFormat == WordlistFormat::AnkiText, "should detect anki_text");
  require(p.detectedLang == "en", "should detect en");
  require(p.validEntries == 2u, "should parse 2 anki cards");
  const auto e0 = weakkey::storage::json::parse(p.wordBankRecord.entries[0].json);
  require(*e0.find("text")->string() == "ubiquitous", "HTML and sound tag must be stripped from word");
  require(*e0.find("note")->string() == "present & everywhere common", "HTML tags and entities stripped in note");
  const auto e1 = weakkey::storage::json::parse(p.wordBankRecord.entries[1].json);
  require(*e1.find("text")->string() == "ephemeral", "second anki card word mismatch");
  require(e1.find("note")->string()->find("sound") == std::string::npos, "case-insensitive [SOUND:...] must be stripped");
}

void testFormat5CsvRfc4180() {
  const std::string csv =
      "word,weight,note\n"
      "\"latency\",15,\"time delay, e.g. \"\"p95\"\"\"\n"
      "\"throughput\",3,\"items per sec\nline two\"\n";
  const auto p = parseWordlistPreview(csv);
  require(p.detectedFormat == WordlistFormat::Csv, "should detect csv");
  require(p.detectedLang == "en", "should detect en");
  require(p.detectedKind == "corpus", "differing weights 15 and 3 -> corpus");
  require(p.hasExplicitWeights, "should detect explicit differing weights");
  require(p.validEntries == 2u, "should parse 2 RFC 4180 records");

  const auto e0 = weakkey::storage::json::parse(p.wordBankRecord.entries[0].json);
  require(*e0.find("note")->string() == "time delay, e.g. \"p95\"", "RFC 4180 escaped quotes and comma");
  const auto e1 = weakkey::storage::json::parse(p.wordBankRecord.entries[1].json);
  require(*e1.find("note")->string() == "items per sec\nline two", "RFC 4180 embedded newline inside quotes");
}

void testFormat6TxtAndExcelPaste() {
  // Excel/WPS clipboard paste (tab-separated).
  const std::string excel =
      "word\tweight\tnote\n"
      "kernel\t10\tcore\n"
      "socket\t4\tnetwork\n";
  const auto pExcel = parseWordlistPreview(excel);
  require(pExcel.detectedFormat == WordlistFormat::Txt, "Excel TSV paste should be detected as txt");
  require(pExcel.validEntries == 2u, "Excel paste should parse 2 entries");
  require(pExcel.hasExplicitWeights, "Excel paste differing weights");
  require(pExcel.detectedKind == "corpus", "Excel paste differing weights -> corpus");

  // Plain English prose (sentence punctuation + avg >= 6 words per line -> corpus).
  const std::string prose =
      "The quick brown fox jumps over the lazy dog in the quiet morning.\n"
      "Another quick brown fox runs across the green field while the sun rises.\n";
  const auto pProse = parseWordlistPreview(prose);
  require(pProse.detectedFormat == WordlistFormat::Txt, "prose should be detected as txt");
  require(pProse.detectedLang == "en", "prose should be en");
  require(pProse.detectedKind == "corpus", "prose with sentence punct and avg>=6 words/line -> corpus");
  require(pProse.deduplicatedCount > 0u, "prose should deduplicate repeated words like 'the'");
}

void testZhFmmAndPolyphoneDisambiguation() {
  // "银行" is in polyphone phrase table -> automatically disambiguated as "yin hang".
  // Standalone "重" is an ambiguous polyphone (zhong / chong).
  // "\xf0\xa0\x80\x80" (U+20000) is unmapped in the 8,105 char table.
  const std::string raw =
      "银行\n"
      "重\n"
      "重\n"
      "\xf0\xa0\x80\x80\n";

  const auto p1 = parseWordlistPreview(raw);
  require(p1.detectedLang == "zh", "should auto-detect zh");
  require(p1.validEntries == 2u, "should keep 2 valid mapped entries (银行, 重)");
  require(p1.deduplicatedCount == 1u, "duplicate 重 should be deduplicated");
  require(p1.unmappedLines.size() == 1u, "U+20000 should be reported in unmappedLines");
  require(p1.coverageRatio > 0.0 && p1.coverageRatio <= 1.0, "zh 58-dim coverageRatio should be in (0,1]");

  // Check phrase disambiguation for 银行.
  const auto e0 = weakkey::storage::json::parse(p1.wordBankRecord.entries[0].json);
  require(*e0.find("pinyin")->string() == "yin hang", "银行 should be FMM-disambiguated to yin hang");

  // Check unresolved polyphone for 重.
  require(p1.ambiguousItems.size() == 1u, "standalone 重 should produce 1 ambiguous item");
  require(p1.ambiguousItems[0].word == "重", "ambiguous word should be 重");
  require(p1.ambiguousItems[0].charIndex == 0u, "ambiguous charIndex should be 0");
  require(p1.ambiguousItems[0].occurrenceCount == 2, "occurrenceCount should reflect merged count 2");
  require(p1.ambiguousItems[0].candidates.size() >= 2u, "polyphone should have >=2 candidates");

  // Re-parse with polyphoneOverrides to lock 重 -> chong.
  ParseOptions opts;
  opts.polyphoneOverrides["重@0"] = "chong";
  const auto p2 = parseWordlistPreview(raw, opts);
  require(p2.ambiguousItems.empty(), "overridden polyphone must clear ambiguousItems");
  const auto e1 = weakkey::storage::json::parse(p2.wordBankRecord.entries[1].json);
  require(*e1.find("pinyin")->string() == "chong", "overridden 重 must have pinyin chong");
  require(p2.bankHash != p1.bankHash, "changing reading must change bankHash");
}

void testFrequencyShrinkageAndGuardrails() {
  // 1. Unweighted list: auto and bank_only must fall back to general, bankOnlyAllowed == false.
  const auto listPreview = parseWordlistPreview("apple\nbanana\ncherry\n");
  require(listPreview.detectedKind == "list" && !listPreview.hasExplicitWeights, "must be unweighted list");

  const auto fAutoList = computeEffectiveFrequencies(listPreview.wordBankRecord, "auto");
  require(fAutoList.provenance.effectiveMode == "general", "unweighted list auto must fall back to general");
  require(approxEqual(fAutoList.lambda, 0.0), "unweighted list auto lambda must be 0");
  require(!fAutoList.provenance.bankOnlyAllowed, "unweighted list must disallow bank_only");

  const auto fBankOnlyList = computeEffectiveFrequencies(listPreview.wordBankRecord, "bank_only");
  require(fBankOnlyList.provenance.effectiveMode == "general", "unweighted list bank_only must fall back to general");
  require(!fBankOnlyList.provenance.bankOnlyAllowed, "unweighted list bankOnlyAllowed must be false");

  // 2. Weighted English corpus with exact N = 5000 tokens -> lambda = 5000 / (5000 + 5000) = 0.5.
  const std::string enCorpusCsv =
      "word,weight\n"
      "qx,4000\n"
      "th,1000\n";
  const auto enCorp = parseWordlistPreview(enCorpusCsv);
  require(enCorp.detectedKind == "corpus", "weighted CSV must be corpus");
  require(enCorp.wordBankRecord.tokenCount == 5000, "EN corpus tokenCount must be 5000");

  const auto fEnGeneral = computeEffectiveFrequencies(enCorp.wordBankRecord, "general");
  const auto fEnAuto = computeEffectiveFrequencies(enCorp.wordBankRecord, "auto");
  const auto fEnBankOnly = computeEffectiveFrequencies(enCorp.wordBankRecord, "bank_only");

  require(fEnGeneral.provenance.effectiveMode == "general", "general mode mismatch");
  require(approxEqual(fEnGeneral.lambda, 0.0), "general lambda must be 0");

  require(fEnAuto.provenance.effectiveMode == "auto", "auto mode mismatch");
  require(fEnAuto.provenance.bankOnlyAllowed, "corpus must allow bank_only");
  require(approxEqual(fEnAuto.lambda, 0.5), "N=5000 must give lambda=0.5");
  require(approxEqual(fEnAuto.provenance.shrinkagePct, 50.0), "N=5000 must give shrinkagePct=50.0");

  // Empirical freq of "qx" = 1000 * 4000 / 5000 = 800.0; general freq of "qx" = 0.05.
  const double expectedAutoQx = 0.5 * WordBank::instance().bigramFrequency("qx") + 0.5 * 800.0;
  require(approxEqual(fEnAuto.frequencies.at("qx"), expectedAutoQx, 1e-5), "EN auto shrinkage formula mismatch");

  require(fEnBankOnly.provenance.effectiveMode == "bank_only", "bank_only mode mismatch");
  require(approxEqual(fEnBankOnly.frequencies.at("qx"), 800.0, 1e-5), "EN bank_only empirical freq mismatch");
  require(approxEqual(fEnBankOnly.frequencies.at("he"), 0.05, 1e-6), "EN bank_only zero-occurrence floor must be 0.05");

  // 3. Weighted Chinese corpus with N = 5000 Hanzi characters (2500 occurrences of 2-char words).
  const std::string zhCorpusCsv =
      "word,pinyin,weight\n"
      "中国,zhong guo,2000\n"
      "北京,bei jing,500\n";
  const auto zhCorp = parseWordlistPreview(zhCorpusCsv);
  require(zhCorp.detectedLang == "zh" && zhCorp.detectedKind == "corpus", "ZH corpus detection failed");
  require(zhCorp.wordBankRecord.tokenCount == 5000, "ZH corpus tokenCount (Hanzi chars) must be 5000");

  const auto fZhAuto = computeEffectiveFrequencies(zhCorp.wordBankRecord, "auto");
  const auto fZhBankOnly = computeEffectiveFrequencies(zhCorp.wordBankRecord, "bank_only");
  require(approxEqual(fZhAuto.lambda, 0.5), "ZH N=5000 Hanzi must give lambda=0.5");
  require(approxEqual(fZhBankOnly.frequencies.at("zhong"), 400.0, 1e-5), "ZH bank_only zhong freq must be 400");
  require(approxEqual(fZhBankOnly.frequencies.at("a"), 0.05, 1e-6), "ZH bank_only unseen syllable floor must be 0.05");
}

void testCsvFormulaInjectionExport() {
  WordBankRecord bank;
  bank.id = "test-sec";
  bank.name = "Security Test";
  bank.lang = "en";
  bank.kind = "list";
  bank.entries.push_back(WordBankEntry{"{\"text\":\"=SUM(A1:A2)\",\"count\":1,\"note\":\"+cmd|'/C calc'!A0\"}"});
  bank.entries.push_back(WordBankEntry{"{\"text\":\"-2+3\",\"count\":1,\"note\":\"@SUM(1+1)\"}"});
  bank.entries.push_back(WordBankEntry{"{\"text\":\"\\tindented\",\"count\":1,\"note\":\"\\rcarriage\"}"});

  const std::string csv = exportWordBankCsvBom(bank);
  require(csv.size() >= 3u &&
          static_cast<unsigned char>(csv[0]) == 0xefu &&
          static_cast<unsigned char>(csv[1]) == 0xbbu &&
          static_cast<unsigned char>(csv[2]) == 0xbfu,
          "CSV export must start with UTF-8 BOM");
  require(csv.find("'=SUM(A1:A2)") != std::string::npos, "= cell must be prefixed with '");
  require(csv.find("'+cmd|'/C calc'!A0") != std::string::npos, "+ cell must be prefixed with '");
  require(csv.find("'-2+3") != std::string::npos, "- cell must be prefixed with '");
  require(csv.find("'@SUM(1+1)") != std::string::npos, "@ cell must be prefixed with '");
  require(csv.find("'\tindented") != std::string::npos, "tab-leading cell must be prefixed with '");
  require(csv.find("'\rcarriage") != std::string::npos, "CR-leading cell must be prefixed with '");
}

void testBuiltinTemplateExportRoundtrip() {
  // English built-in (~3,300 words) across TSV, CSV-BOM, and .wkpack.json.
  const std::size_t expectedEnCount = WordBank::instance().words().size();
  require(expectedEnCount >= 3000u, "built-in EN bank should have ~3,300 words");

  const std::string enTsv = exportBuiltinTemplate("en", ExportFormat::Tsv);
  const std::string enCsv = exportBuiltinTemplate("en", ExportFormat::CsvBom);
  const std::string enPack = exportBuiltinTemplate("en", ExportFormat::PackJson);

  const auto pEnTsv = parseWordlistPreview(enTsv);
  const auto pEnCsv = parseWordlistPreview(enCsv);
  const auto pEnPack = parseWordlistPreview(enPack);

  require(pEnTsv.detectedFormat == WordlistFormat::WeakkeyTsv, "EN template TSV format mismatch");
  require(pEnCsv.detectedFormat == WordlistFormat::Csv, "EN template CSV format mismatch");
  require(pEnPack.detectedFormat == WordlistFormat::WeakkeyPackJson, "EN template PackJson format mismatch");

  require(pEnTsv.validEntries == expectedEnCount, "EN TSV roundtrip entry count mismatch");
  require(pEnCsv.validEntries == expectedEnCount, "EN CSV roundtrip entry count mismatch");
  require(pEnPack.validEntries == expectedEnCount, "EN PackJson roundtrip entry count mismatch");

  require(pEnTsv.bankHash == pEnCsv.bankHash && pEnTsv.bankHash == pEnPack.bankHash,
          "EN built-in roundtrip bankHash must match across TSV/CSV/PackJson");
  require(approxEqual(pEnTsv.coverageRatio, 1.0, 1e-6), "EN built-in coverageRatio should be 1.0");

  // Chinese built-in (~3,000 words) across TSV, CSV-BOM, and .wkpack.json.
  const std::size_t expectedZhCount = ZhWordBank::instance().entries().size();
  require(expectedZhCount >= 2900u, "built-in ZH bank should have ~3,000 words");

  const std::string zhTsv = exportBuiltinTemplate("zh", ExportFormat::Tsv);
  const std::string zhCsv = exportBuiltinTemplate("zh", ExportFormat::CsvBom);
  const std::string zhPack = exportBuiltinTemplate("zh", ExportFormat::PackJson);

  const auto pZhTsv = parseWordlistPreview(zhTsv);
  const auto pZhCsv = parseWordlistPreview(zhCsv);
  const auto pZhPack = parseWordlistPreview(zhPack);

  require(pZhTsv.detectedFormat == WordlistFormat::WeakkeyTsv, "ZH template TSV format mismatch");
  require(pZhCsv.detectedFormat == WordlistFormat::Csv, "ZH template CSV format mismatch");
  require(pZhPack.detectedFormat == WordlistFormat::WeakkeyPackJson, "ZH template PackJson format mismatch");

  require(pZhTsv.validEntries == expectedZhCount, "ZH TSV roundtrip entry count mismatch");
  require(pZhCsv.validEntries == expectedZhCount, "ZH CSV roundtrip entry count mismatch");
  require(pZhPack.validEntries == expectedZhCount, "ZH PackJson roundtrip entry count mismatch");
  require(pZhTsv.ambiguousItems.empty(), "ZH built-in template roundtrip must have 0 ambiguous items");

  require(pZhTsv.bankHash == pZhCsv.bankHash && pZhTsv.bankHash == pZhPack.bankHash,
          "ZH built-in roundtrip bankHash must match across TSV/CSV/PackJson");
  require(pZhTsv.coverageRatio >= 0.95, "ZH built-in 58-dim coverageRatio should be >= 0.95");
}

} // namespace

int main() {
  try {
    testSha256AndBankHash();
    {
      ParseOptions opt;
      opt.bankId = "th";
      const auto deck = parseWordlistPreview("the\nthese\nthere\nthen\nthat\nthing\nthem\nother\nthin\nthey\nthink\nthunder\nthank\nthird\nthus\nthis", opt).wordBankRecord;
      GenerationV3 req;
      req.mode = Mode::Bigram;
      req.count = 10;
      req.seed = 1;
      req.focus = {"th"};
      req.strength = "max";
      require(generateV3(req, deck).text == "thank them then thin thus the thing the other these", "Max pair power for installed decks");
    }
    testPreprocessingAndGuards();
    testFormat1WeakkeyPackJson();
    testFormat2QwertyLearnerJson();
    testFormat3WeakkeyTsv();
    testFormat4AnkiText();
    testFormat5CsvRfc4180();
    testFormat6TxtAndExcelPaste();
    testZhFmmAndPolyphoneDisambiguation();
    testFrequencyShrinkageAndGuardrails();
    testCsvFormulaInjectionExport();
    testBuiltinTemplateExportRoundtrip();
    std::cout << "ALL WORDLIST_CODEC TESTS PASSED (12/12)\n";
    return 0;
  } catch (const std::exception& ex) {
    std::cerr << ex.what() << "\n";
    return 1;
  }
}

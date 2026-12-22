#include "core/wordlist_codec.hpp"

#include "core/pinyin_tables.hpp"
#include "core/word_bank.hpp"
#include "core/zh_fmm_annotator.hpp"
#include "core/zh_word_bank.hpp"
#include "storage/mini_json.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <limits>
#include <set>
#include <sstream>
#include <unordered_set>
#include <utility>

namespace weakkey::core {
namespace {

using weakkey::storage::json::Value;

constexpr std::array<std::uint32_t, 64> kSha256K = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

constexpr std::uint32_t rotr32(std::uint32_t x, unsigned n) noexcept {
  return (x >> n) | (x << (32u - n));
}

bool isCjkCodepoint(char32_t cp) noexcept {
  return (cp >= 0x4e00u && cp <= 0x9fffu) ||
         (cp >= 0x3400u && cp <= 0x4dbfu) ||
         (cp >= 0x20000u && cp <= 0x2a6dfu) ||
         (cp >= 0x2a700u && cp <= 0x2b73fu) ||
         (cp >= 0x2b740u && cp <= 0x2b81fu) ||
         (cp >= 0x2b820u && cp <= 0x2ceafu) ||
         (cp >= 0xf900u && cp <= 0xfaffu);
}

std::u32string decodeUtf8(std::string_view s) {
  std::u32string out;
  out.reserve(s.size());
  std::size_t i = 0;
  while (i < s.size()) {
    const auto b0 = static_cast<unsigned char>(s[i]);
    if (b0 < 0x80u) {
      out.push_back(static_cast<char32_t>(b0));
      ++i;
    } else if ((b0 & 0xe0u) == 0xc0u && i + 1 < s.size()) {
      const auto b1 = static_cast<unsigned char>(s[i + 1]);
      if ((b1 & 0xc0u) == 0x80u) {
        const char32_t cp = (static_cast<char32_t>(b0 & 0x1fu) << 6u) |
                            static_cast<char32_t>(b1 & 0x3fu);
        if (cp >= 0x80u) {
          out.push_back(cp);
          i += 2;
          continue;
        }
      }
      out.push_back(0xfffdu);
      ++i;
    } else if ((b0 & 0xf0u) == 0xe0u && i + 2 < s.size()) {
      const auto b1 = static_cast<unsigned char>(s[i + 1]);
      const auto b2 = static_cast<unsigned char>(s[i + 2]);
      if ((b1 & 0xc0u) == 0x80u && (b2 & 0xc0u) == 0x80u) {
        const char32_t cp = (static_cast<char32_t>(b0 & 0x0fu) << 12u) |
                            (static_cast<char32_t>(b1 & 0x3fu) << 6u) |
                            static_cast<char32_t>(b2 & 0x3fu);
        if (cp >= 0x800u && isUnicodeScalar(cp)) {
          out.push_back(cp);
          i += 3;
          continue;
        }
      }
      out.push_back(0xfffdu);
      ++i;
    } else if ((b0 & 0xf8u) == 0xf0u && i + 3 < s.size()) {
      const auto b1 = static_cast<unsigned char>(s[i + 1]);
      const auto b2 = static_cast<unsigned char>(s[i + 2]);
      const auto b3 = static_cast<unsigned char>(s[i + 3]);
      if ((b1 & 0xc0u) == 0x80u && (b2 & 0xc0u) == 0x80u && (b3 & 0xc0u) == 0x80u) {
        const char32_t cp = (static_cast<char32_t>(b0 & 0x07u) << 18u) |
                            (static_cast<char32_t>(b1 & 0x3fu) << 12u) |
                            (static_cast<char32_t>(b2 & 0x3fu) << 6u) |
                            static_cast<char32_t>(b3 & 0x3fu);
        if (cp >= 0x10000u && isUnicodeScalar(cp)) {
          out.push_back(cp);
          i += 4;
          continue;
        }
      }
      out.push_back(0xfffdu);
      ++i;
    } else {
      out.push_back(0xfffdu);
      ++i;
    }
  }
  return out;
}

void appendUtf8(std::string& out, char32_t cp) {
  if (!isUnicodeScalar(cp)) return;
  if (cp < 0x80u) {
    out.push_back(static_cast<char>(cp));
  } else if (cp < 0x800u) {
    out.push_back(static_cast<char>(0xc0u | (cp >> 6u)));
    out.push_back(static_cast<char>(0x80u | (cp & 0x3fu)));
  } else if (cp < 0x10000u) {
    out.push_back(static_cast<char>(0xe0u | (cp >> 12u)));
    out.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3fu)));
    out.push_back(static_cast<char>(0x80u | (cp & 0x3fu)));
  } else {
    out.push_back(static_cast<char>(0xf0u | (cp >> 18u)));
    out.push_back(static_cast<char>(0x80u | ((cp >> 12u) & 0x3fu)));
    out.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3fu)));
    out.push_back(static_cast<char>(0x80u | (cp & 0x3fu)));
  }
}

std::string preprocessText(std::string_view raw) {
  // Strip leading UTF-8 BOM if present.
  if (raw.size() >= 3u &&
      static_cast<unsigned char>(raw[0]) == 0xefu &&
      static_cast<unsigned char>(raw[1]) == 0xbbu &&
      static_cast<unsigned char>(raw[2]) == 0xbfu) {
    raw.remove_prefix(3u);
  }

  std::string out;
  out.reserve(raw.size());
  const std::u32string cps = decodeUtf8(raw);
  for (std::size_t i = 0; i < cps.size(); ++i) {
    const char32_t cp = cps[i];
    if (cp == U'\r') {
      if (i + 1 < cps.size() && cps[i + 1] == U'\n') {
        ++i;
      }
      out.push_back('\n');
      continue;
    }
    if (cp == 0x3000u) {
      out.push_back(' ');
      continue;
    }
    if ((cp >= 0x200bu && cp <= 0x200du) || cp == 0xfeffu) {
      continue;
    }
    if ((cp < 0x20u && cp != U'\t' && cp != U'\n') || cp == 0x7fu || (cp >= 0x80u && cp <= 0x9fu)) {
      continue;
    }
    appendUtf8(out, cp);
  }
  return out;
}

std::string trimAscii(std::string_view s) {
  std::size_t start = 0;
  while (start < s.size() && (s[start] == ' ' || s[start] == '\t' || s[start] == '\r' || s[start] == '\n')) {
    ++start;
  }
  std::size_t end = s.size();
  while (end > start && (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\r' || s[end - 1] == '\n')) {
    --end;
  }
  return std::string(s.substr(start, end - start));
}

std::string toLowerAscii(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (const char c : s) {
    if (c >= 'A' && c <= 'Z') {
      out.push_back(static_cast<char>(c - 'A' + 'a'));
    } else {
      out.push_back(c);
    }
  }
  return out;
}

bool containsCjk(std::string_view s) {
  const std::u32string cps = decodeUtf8(s);
  for (const char32_t cp : cps) {
    if (isCjkCodepoint(cp)) return true;
  }
  return false;
}

std::size_t countCodepoints(std::string_view s) {
  return decodeUtf8(s).size();
}

std::vector<std::string> splitWhitespace(std::string_view s) {
  std::vector<std::string> out;
  std::size_t i = 0;
  while (i < s.size()) {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) ++i;
    const std::size_t start = i;
    while (i < s.size() && s[i] != ' ' && s[i] != '\t' && s[i] != '\r' && s[i] != '\n') ++i;
    if (i > start) out.emplace_back(s.substr(start, i - start));
  }
  return out;
}

std::vector<std::string> splitByDelim(std::string_view s, char delim) {
  std::vector<std::string> out;
  std::size_t pos = 0;
  while (true) {
    const std::size_t next = s.find(delim, pos);
    if (next == std::string_view::npos) {
      out.emplace_back(s.substr(pos));
      break;
    }
    out.emplace_back(s.substr(pos, next - pos));
    pos = next + 1;
  }
  return out;
}

std::optional<double> parsePositiveDouble(std::string_view raw) {
  const std::string trimmed = trimAscii(raw);
  if (trimmed.empty()) return std::nullopt;
  char* endPtr = nullptr;
  const double val = std::strtod(trimmed.c_str(), &endPtr);
  if (endPtr != trimmed.c_str() + trimmed.size() || !std::isfinite(val) || val <= 0.0) {
    return std::nullopt;
  }
  return val;
}

std::string formatCanonicalCount(double value) {
  if (!std::isfinite(value) || value <= 0.0) return "1";
  const double rounded = std::round(value);
  if (std::fabs(value - rounded) < 1e-9 && rounded >= 1.0 && rounded <= 9007199254740991.0) {
    return std::to_string(static_cast<std::int64_t>(rounded));
  }
  return weakkey::storage::json::formatNumber(value);
}

std::string stripHtmlAndSound(std::string_view raw) {
  // Strip [sound:...] case-insensitively and <...> HTML tags.
  std::string step1;
  step1.reserve(raw.size());
  std::size_t i = 0;
  while (i < raw.size()) {
    if (raw[i] == '[' && i + 7 <= raw.size()) {
      const std::string prefix = toLowerAscii(raw.substr(i, 7));
      if (prefix == "[sound:") {
        const std::size_t close = raw.find(']', i + 7);
        if (close != std::string_view::npos) {
          i = close + 1;
          continue;
        }
      }
    }
    if (raw[i] == '<') {
      const std::size_t close = raw.find('>', i + 1);
      if (close != std::string_view::npos) {
        // Insert a space if stripping a block/break tag to avoid word concatenation.
        const std::string tag = toLowerAscii(raw.substr(i + 1, close - i - 1));
        if (tag == "br" || tag == "br/" || tag == "br /" || tag == "/div" || tag == "/p" || tag == "div" || tag == "p") {
          step1.push_back(' ');
        }
        i = close + 1;
        continue;
      }
    }
    step1.push_back(raw[i]);
    ++i;
  }

  // Decode common HTML entities.
  std::string out;
  out.reserve(step1.size());
  for (std::size_t p = 0; p < step1.size();) {
    if (step1[p] == '&') {
      const std::string_view rem = std::string_view(step1).substr(p);
      if (rem.starts_with("&nbsp;")) {
        out.push_back(' ');
        p += 6;
        continue;
      }
      if (rem.starts_with("&amp;")) {
        out.push_back('&');
        p += 5;
        continue;
      }
      if (rem.starts_with("&lt;")) {
        out.push_back('<');
        p += 4;
        continue;
      }
      if (rem.starts_with("&gt;")) {
        out.push_back('>');
        p += 4;
        continue;
      }
      if (rem.starts_with("&quot;")) {
        out.push_back('"');
        p += 6;
        continue;
      }
      if (rem.starts_with("&#39;") || rem.starts_with("&apos;")) {
        out.push_back('\'');
        p += rem.starts_with("&#39;") ? 5 : 6;
        continue;
      }
    }
    out.push_back(step1[p]);
    ++p;
  }
  return trimAscii(out);
}

bool hasHtmlOrSoundMarkup(std::string_view s) {
  const std::string lower = toLowerAscii(s);
  if (lower.find("[sound:") != std::string::npos) return true;
  std::size_t lt = s.find('<');
  while (lt != std::string_view::npos) {
    const std::size_t gt = s.find('>', lt + 1);
    if (gt != std::string_view::npos && gt > lt + 1) {
      const char next = s[lt + 1];
      if ((next >= 'a' && next <= 'z') || (next >= 'A' && next <= 'Z') || next == '/') {
        return true;
      }
    }
    lt = s.find('<', lt + 1);
  }
  return false;
}

bool hasSentencePunctuation(std::string_view text) {
  const std::u32string cps = decodeUtf8(text);
  for (const char32_t cp : cps) {
    if (cp == U'.' || cp == U'!' || cp == U'?' ||
        cp == 0x3002u || cp == 0xff01u || cp == 0xff1fu) {
      return true;
    }
  }
  return false;
}

struct CsvRecord {
  std::size_t lineNo = 1;
  std::vector<std::string> fields;
};

std::vector<CsvRecord> parseRfc4180Csv(std::string_view text, char delim = ',') {
  std::vector<CsvRecord> records;
  CsvRecord current;
  current.lineNo = 1;
  std::string field;
  bool inQuotes = false;
  bool fieldHasContent = false;
  std::size_t currentLine = 1;

  for (std::size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    if (inQuotes) {
      if (c == '"') {
        if (i + 1 < text.size() && text[i + 1] == '"') {
          field.push_back('"');
          ++i;
        } else {
          inQuotes = false;
        }
      } else {
        if (c == '\n') ++currentLine;
        field.push_back(c);
      }
    } else {
      if (c == '"' && field.empty() && !fieldHasContent) {
        inQuotes = true;
        fieldHasContent = true;
      } else if (c == delim) {
        current.fields.push_back(std::move(field));
        field.clear();
        fieldHasContent = false;
      } else if (c == '\n') {
        current.fields.push_back(std::move(field));
        field.clear();
        fieldHasContent = false;
        // Skip completely empty lines.
        bool allEmpty = true;
        for (const auto& f : current.fields) {
          if (!trimAscii(f).empty()) {
            allEmpty = false;
            break;
          }
        }
        if (!allEmpty) {
          records.push_back(std::move(current));
        }
        ++currentLine;
        current = CsvRecord{};
        current.lineNo = currentLine;
      } else {
        field.push_back(c);
        fieldHasContent = true;
      }
    }
  }

  if (fieldHasContent || !field.empty() || !current.fields.empty()) {
    current.fields.push_back(std::move(field));
    bool allEmpty = true;
    for (const auto& f : current.fields) {
      if (!trimAscii(f).empty()) {
        allEmpty = false;
        break;
      }
    }
    if (!allEmpty) {
      records.push_back(std::move(current));
    }
  }
  return records;
}

struct ColumnMapping {
  int wordCol = -1;
  int pinyinCol = -1;
  int weightCol = -1;
  int noteCol = -1;
  bool recognized = false;
};

ColumnMapping detectHeaderColumns(const std::vector<std::string>& cols) {
  ColumnMapping m;
  int matched = 0;
  for (std::size_t i = 0; i < cols.size(); ++i) {
    const std::string key = toLowerAscii(trimAscii(cols[i]));
    if (key == "word" || key == "text" || key == "term" || key == "hanzi" || key == "entry") {
      if (m.wordCol < 0) m.wordCol = static_cast<int>(i);
      ++matched;
    } else if (key == "pinyin" || key == "reading" || key == "py") {
      if (m.pinyinCol < 0) m.pinyinCol = static_cast<int>(i);
      ++matched;
    } else if (key == "weight" || key == "freq" || key == "frequency" || key == "count") {
      if (m.weightCol < 0) m.weightCol = static_cast<int>(i);
      ++matched;
    } else if (key == "note" || key == "notes" || key == "meaning" || key == "trans" ||
               key == "translation" || key == "definition" || key == "gloss") {
      if (m.noteCol < 0) m.noteCol = static_cast<int>(i);
      ++matched;
    }
  }
  if (m.wordCol >= 0 && matched >= 1 && (cols.size() == 1u || matched >= 2 || cols.size() <= 4u)) {
    m.recognized = true;
  }
  return m;
}

bool looksLikePinyinField(std::string_view raw) {
  const std::string norm = normalizePinyinReading(raw);
  if (norm.empty()) return false;
  const auto syls = splitWhitespace(norm);
  if (syls.empty()) return false;
  for (const auto& s : syls) {
    if (!weakkey::v3::lookupSyllable(s)) return false;
  }
  return true;
}

struct RawRow {
  std::size_t lineNo = 0;
  std::string word;
  std::string pinyin;
  std::optional<double> weight;
  std::string note;
};

void assignInferredColumns(const std::vector<std::string>& cols, RawRow& row) {
  if (cols.empty()) return;
  row.word = trimAscii(cols[0]);
  const bool wordIsCjk = containsCjk(row.word);
  for (std::size_t i = 1; i < cols.size(); ++i) {
    const std::string val = trimAscii(cols[i]);
    if (val.empty()) continue;
    if (!row.weight.has_value()) {
      if (const auto w = parsePositiveDouble(val)) {
        row.weight = *w;
        continue;
      }
    }
    if (row.pinyin.empty() && wordIsCjk && looksLikePinyinField(val)) {
      row.pinyin = val;
      continue;
    }
    if (row.note.empty()) {
      row.note = val;
    }
  }
}

void assignMappedColumns(const std::vector<std::string>& cols, const ColumnMapping& map, RawRow& row) {
  if (map.wordCol >= 0 && static_cast<std::size_t>(map.wordCol) < cols.size()) {
    row.word = trimAscii(cols[static_cast<std::size_t>(map.wordCol)]);
  }
  if (map.pinyinCol >= 0 && static_cast<std::size_t>(map.pinyinCol) < cols.size()) {
    row.pinyin = trimAscii(cols[static_cast<std::size_t>(map.pinyinCol)]);
  }
  if (map.weightCol >= 0 && static_cast<std::size_t>(map.weightCol) < cols.size()) {
    row.weight = parsePositiveDouble(cols[static_cast<std::size_t>(map.weightCol)]);
  }
  if (map.noteCol >= 0 && static_cast<std::size_t>(map.noteCol) < cols.size()) {
    row.note = trimAscii(cols[static_cast<std::size_t>(map.noteCol)]);
  }
}

struct ParsedDocument {
  WordlistFormat format = WordlistFormat::Unknown;
  std::string headerName;
  std::string headerLang;
  std::string headerKind;
  std::string headerFreqMode;
  std::string headerId;
  int headerRevision = 1;
  bool forceListKind = false;
  std::size_t totalLines = 0;
  std::size_t nonEmptyLineCount = 0;
  std::size_t rawTokenCountForAvg = 0;
  std::vector<RawRow> rows;
  std::vector<SkippedLineReason> parseSkipped;
};

std::vector<std::pair<std::size_t, std::string_view>> splitLinesWithNumbers(std::string_view text) {
  std::vector<std::pair<std::size_t, std::string_view>> lines;
  std::size_t pos = 0;
  std::size_t lineNo = 1;
  while (pos <= text.size()) {
    const std::size_t nl = text.find('\n', pos);
    if (nl == std::string_view::npos) {
      if (pos < text.size()) {
        lines.emplace_back(lineNo, text.substr(pos));
      }
      break;
    }
    lines.emplace_back(lineNo, text.substr(pos, nl - pos));
    pos = nl + 1;
    ++lineNo;
  }
  return lines;
}

bool tryParseWeakkeyPackJson(std::string_view text, ParsedDocument& doc) {
  const std::string trimmed = trimAscii(text);
  if (trimmed.empty() || trimmed.front() != '{') return false;
  Value root;
  try {
    root = weakkey::storage::json::parse(trimmed);
  } catch (...) {
    return false;
  }
  const auto* fmt = root.find("format");
  if (!fmt || !fmt->string() || *fmt->string() != "weakkey-pack") return false;

  doc.format = WordlistFormat::WeakkeyPackJson;
  if (const auto* meta = root.find("meta"); meta && meta->object()) {
    if (const auto* v = meta->find("name"); v && v->string()) doc.headerName = *v->string();
    if (const auto* v = meta->find("lang"); v && v->string()) doc.headerLang = toLowerAscii(*v->string());
    if (const auto* v = meta->find("kind"); v && v->string()) doc.headerKind = toLowerAscii(*v->string());
    if (const auto* v = meta->find("freqMode"); v && v->string()) doc.headerFreqMode = toLowerAscii(*v->string());
    if (const auto* v = meta->find("id"); v && v->string()) doc.headerId = *v->string();
    if (const auto* v = meta->find("revision"); v && v->isNumber()) doc.headerRevision = static_cast<int>(v->number());
  }
  if (doc.headerName.empty()) {
    if (const auto* v = root.find("name"); v && v->string()) doc.headerName = *v->string();
  }
  if (doc.headerLang.empty()) {
    if (const auto* v = root.find("lang"); v && v->string()) doc.headerLang = toLowerAscii(*v->string());
  }
  if (doc.headerKind.empty()) {
    if (const auto* v = root.find("kind"); v && v->string()) doc.headerKind = toLowerAscii(*v->string());
  }

  const auto* entries = root.find("entries");
  if (entries && entries->array()) {
    doc.totalLines = entries->array()->size();
    for (std::size_t i = 0; i < entries->array()->size(); ++i) {
      const Value& item = (*entries->array())[i];
      if (!item.object()) {
        doc.parseSkipped.push_back({i + 1, "invalid_json_entry"});
        continue;
      }
      RawRow row;
      row.lineNo = i + 1;
      if (const auto* v = item.find("text"); v && v->string()) row.word = *v->string();
      else if (const auto* v2 = item.find("word"); v2 && v2->string()) row.word = *v2->string();
      else if (const auto* alias=item.find("w"); alias && alias->string()) row.word=*alias->string();
      else if (const auto* v3 = item.find("term"); v3 && v3->string()) row.word = *v3->string();

      if (const auto* py = item.find("pinyin")) {
        if (py->string()) {
          row.pinyin = *py->string();
        } else if (py->array()) {
          std::string joined;
          for (const auto& s : *py->array()) {
            if (s.string() && !s.string()->empty()) {
              if (!joined.empty()) joined.push_back(' ');
              joined += *s.string();
            }
          }
          row.pinyin = std::move(joined);
        }
      }
      if (const auto* w = item.find("weight"); w && w->isNumber() && w->number() > 0.0) {
        row.weight = w->number();
      } else if (const auto* c = item.find("count"); c && c->isNumber() && c->number() > 0.0) {
        row.weight = c->number();
      } else if (const auto* f = item.find("freq"); f && f->isNumber() && f->number() > 0.0) {
        row.weight = f->number();
      }
      if (const auto* n = item.find("note"); n && n->string()) {
        row.note = *n->string();
      }
      doc.rows.push_back(std::move(row));
    }
  }
  return true;
}

bool tryParseQwertyLearnerJson(std::string_view text, ParsedDocument& doc) {
  const std::string trimmed = trimAscii(text);
  if (trimmed.empty() || trimmed.front() != '[') return false;
  Value root;
  try {
    root = weakkey::storage::json::parse(trimmed);
  } catch (...) {
    return false;
  }
  if (!root.array() || root.array()->empty()) return false;
  bool hasNameObject = false;
  for (const auto& item : *root.array()) {
    if (item.object() && item.find("name") && item.find("name")->string()) {
      hasNameObject = true;
      break;
    }
  }
  if (!hasNameObject) return false;

  doc.format = WordlistFormat::QwertyLearnerJson;
  doc.forceListKind = true;
  doc.totalLines = root.array()->size();
  for (std::size_t i = 0; i < root.array()->size(); ++i) {
    const Value& item = (*root.array())[i];
    if (!item.object()) {
      doc.parseSkipped.push_back({i + 1, "invalid_json_entry"});
      continue;
    }
    const auto* nameVal = item.find("name");
    if (!nameVal || !nameVal->string()) {
      doc.parseSkipped.push_back({i + 1, "missing_name"});
      continue;
    }
    RawRow row;
    row.lineNo = i + 1;
    row.word = *nameVal->string();
    if (const auto* trans = item.find("trans")) {
      if (trans->array() && !trans->array()->empty() && (*trans->array())[0].string()) {
        row.note = *(*trans->array())[0].string();
      } else if (trans->string()) {
        row.note = *trans->string();
      }
    }
    doc.rows.push_back(std::move(row));
  }
  return true;
}

bool tryParseWeakkeyTsv(const std::vector<std::pair<std::size_t, std::string_view>>& lines, ParsedDocument& doc) {
  std::size_t firstNonEmptyIdx = lines.size();
  for (std::size_t i = 0; i < lines.size(); ++i) {
    if (!trimAscii(lines[i].second).empty()) {
      firstNonEmptyIdx = i;
      break;
    }
  }
  if (firstNonEmptyIdx == lines.size()) return false;
  const std::string firstLine = trimAscii(lines[firstNonEmptyIdx].second);
  if (!firstLine.starts_with("#! weakkey-wordlist")) return false;

  doc.format = WordlistFormat::WeakkeyTsv;
  doc.totalLines = lines.size();

  ColumnMapping colMap;
  for (std::size_t i = firstNonEmptyIdx + 1; i < lines.size(); ++i) {
    const std::size_t lineNo = lines[i].first;
    const std::string_view rawLine = lines[i].second;
    const std::string trimmed = trimAscii(rawLine);
    if (trimmed.empty()) continue;
    if (trimmed.front() == '#') {
      const std::string_view body = std::string_view(trimmed).substr(1);
      const std::size_t colon = body.find(':');
      if (colon != std::string_view::npos) {
        const std::string key = toLowerAscii(trimAscii(body.substr(0, colon)));
        const std::string val = trimAscii(body.substr(colon + 1));
        if (key == "name") doc.headerName = val;
        else if (key == "lang") doc.headerLang = toLowerAscii(val);
        else if (key == "kind") doc.headerKind = toLowerAscii(val);
        else if (key == "freqmode" || key == "freq_mode") doc.headerFreqMode = toLowerAscii(val);
        else if (key == "version") {
          if (const auto v = parsePositiveDouble(val)) doc.headerRevision = static_cast<int>(*v);
        } else if (key == "columns") {
          std::vector<std::string> colNames;
          if (val.find('\t') != std::string::npos) {
            colNames = splitByDelim(val, '\t');
          } else if (val.find(',') != std::string::npos) {
            colNames = splitByDelim(val, ',');
          } else {
            colNames = splitWhitespace(val);
          }
          colMap = detectHeaderColumns(colNames);
        }
      }
      continue;
    }

    const auto cols = splitByDelim(rawLine, '\t');
    RawRow row;
    row.lineNo = lineNo;
    if (colMap.recognized) {
      assignMappedColumns(cols, colMap, row);
    } else {
      assignInferredColumns(cols, row);
    }
    doc.rows.push_back(std::move(row));
  }
  return true;
}

bool tryParseAnkiText(const std::vector<std::pair<std::size_t, std::string_view>>& lines, ParsedDocument& doc) {
  bool hasAnkiHeader = false;
  bool hasTabHtml = false;
  char sep = '\t';

  for (const auto& [lineNo, rawLine] : lines) {
    (void)lineNo;
    const std::string trimmed = trimAscii(rawLine);
    if (trimmed.empty()) continue;
    const std::string lower = toLowerAscii(trimmed);
    if (lower.starts_with("#separator:") || lower.starts_with("#html:") ||
        lower.starts_with("#notetype:") || lower.starts_with("#deck:") ||
        lower.starts_with("#tags column:") || lower.starts_with("#columns:")) {
      hasAnkiHeader = true;
      if (lower.starts_with("#separator:")) {
        const std::string sepVal = toLowerAscii(trimAscii(trimmed.substr(11)));
        if (sepVal == "tab" || sepVal == "\\t") sep = '\t';
        else if (sepVal == "comma" || sepVal == ",") sep = ',';
        else if (sepVal == "semicolon" || sepVal == ";") sep = ';';
        else if (sepVal == "space") sep = ' ';
        else if (sepVal == "pipe" || sepVal == "|") sep = '|';
        else if (sepVal == "colon" || sepVal == ":") sep = ':';
        else if (sepVal.size() == 1u) sep = sepVal[0];
      }
      continue;
    }
    if (!trimmed.starts_with("#")) {
      if (rawLine.find('\t') != std::string_view::npos && hasHtmlOrSoundMarkup(rawLine)) {
        hasTabHtml = true;
      }
      break;
    }
  }

  if (!hasAnkiHeader && !hasTabHtml) return false;

  doc.format = WordlistFormat::AnkiText;
  doc.totalLines = lines.size();

  for (const auto& [lineNo, rawLine] : lines) {
    const std::string trimmed = trimAscii(rawLine);
    if (trimmed.empty() || trimmed.front() == '#') continue;

    std::vector<std::string> cols;
    if (sep == ',') {
      const auto recs = parseRfc4180Csv(rawLine, ',');
      if (!recs.empty()) cols = recs[0].fields;
    } else {
      cols = splitByDelim(rawLine, sep);
    }

    for (auto& c : cols) {
      c = stripHtmlAndSound(c);
    }
    if (cols.empty()) continue;
    RawRow row;
    row.lineNo = lineNo;
    row.word = trimAscii(cols[0]);
    if (cols.size() >= 2u) {
      const std::string c1 = trimAscii(cols[1]);
      if (containsCjk(row.word) && looksLikePinyinField(c1)) {
        row.pinyin = c1;
        if (cols.size() >= 3u) row.note = trimAscii(cols[2]);
      } else {
        row.note = c1;
      }
    }
    doc.rows.push_back(std::move(row));
  }
  return true;
}

bool looksLikeCsvInput(std::string_view text, const std::vector<std::pair<std::size_t, std::string_view>>& lines) {
  std::size_t firstNonEmpty = lines.size();
  std::size_t tabLines = 0;
  std::size_t commaLines = 0;
  std::size_t nonEmpty = 0;
  std::size_t shortFirstColCommaLines = 0;

  for (std::size_t i = 0; i < lines.size(); ++i) {
    const std::string_view line = lines[i].second;
    if (trimAscii(line).empty()) continue;
    if (firstNonEmpty == lines.size()) firstNonEmpty = i;
    ++nonEmpty;
    if (line.find('\t') != std::string_view::npos) ++tabLines;
    const std::size_t comma = line.find(',');
    if (comma != std::string_view::npos) {
      ++commaLines;
      const std::string firstCol = trimAscii(line.substr(0, comma));
      if (splitWhitespace(firstCol).size() <= 3u || (!firstCol.empty() && firstCol.front() == '"')) {
        ++shortFirstColCommaLines;
      }
    }
  }
  if (firstNonEmpty == lines.size() || commaLines == 0) return false;

  // Check if first non-empty line is a recognized CSV header.
  const auto firstRecs = parseRfc4180Csv(lines[firstNonEmpty].second, ',');
  if (!firstRecs.empty() && firstRecs[0].fields.size() >= 2u) {
    const auto map = detectHeaderColumns(firstRecs[0].fields);
    if (map.recognized) return true;
  }

  // If tabs dominate, treat as TSV/Excel paste in Txt mode.
  if (tabLines > 0 && tabLines >= commaLines) return false;

  // Check for quoted CSV fields spanning or escaping commas/newlines.
  if (text.find("\",\"") != std::string_view::npos || text.find("\"\"") != std::string_view::npos) {
    return true;
  }

  // Otherwise, CSV if at least half of non-empty lines have commas with short first column.
  return shortFirstColCommaLines * 2u >= nonEmpty;
}

void parseCsvDocument(std::string_view text, std::size_t totalLines, ParsedDocument& doc) {
  doc.format = WordlistFormat::Csv;
  doc.totalLines = totalLines;
  const auto records = parseRfc4180Csv(text, ',');
  if (records.empty()) return;

  std::size_t startIdx = 0;
  const ColumnMapping map = detectHeaderColumns(records[0].fields);
  if (map.recognized) {
    startIdx = 1;
  }

  for (std::size_t i = startIdx; i < records.size(); ++i) {
    RawRow row;
    row.lineNo = records[i].lineNo;
    if (map.recognized) {
      assignMappedColumns(records[i].fields, map, row);
    } else {
      assignInferredColumns(records[i].fields, row);
    }
    doc.rows.push_back(std::move(row));
  }
}

void parseTxtOrExcelDocument(const std::vector<std::pair<std::size_t, std::string_view>>& lines, ParsedDocument& doc) {
  doc.format = WordlistFormat::Txt;
  doc.totalLines = lines.size();

  bool hasTabs = false;
  for (const auto& [lineNo, line] : lines) {
    (void)lineNo;
    if (line.find('\t') != std::string_view::npos) {
      hasTabs = true;
      break;
    }
  }

  if (hasTabs) {
    ColumnMapping map;
    bool checkedFirst = false;
    for (const auto& [lineNo, rawLine] : lines) {
      if (trimAscii(rawLine).empty()) continue;
      ++doc.nonEmptyLineCount;
      const auto cols = splitByDelim(rawLine, '\t');
      if (!checkedFirst) {
        checkedFirst = true;
        map = detectHeaderColumns(cols);
        if (map.recognized) continue;
      }
      RawRow row;
      row.lineNo = lineNo;
      if (map.recognized) {
        assignMappedColumns(cols, map, row);
      } else {
        assignInferredColumns(cols, row);
      }
      doc.rawTokenCountForAvg += 1;
      doc.rows.push_back(std::move(row));
    }
    return;
  }

  // Plain text line-by-line (with English sentence whitespace tokenization).
  for (const auto& [lineNo, rawLine] : lines) {
    const std::string trimmed = trimAscii(rawLine);
    if (trimmed.empty()) continue;
    ++doc.nonEmptyLineCount;
    const auto tokens = splitWhitespace(trimmed);
    doc.rawTokenCountForAvg += tokens.size();
    if (tokens.size() > 1u) {
      for (const auto& tok : tokens) {
        RawRow row;
        row.lineNo = lineNo;
        row.word = tok;
        doc.rows.push_back(std::move(row));
      }
    } else if (!tokens.empty()) {
      RawRow row;
      row.lineNo = lineNo;
      row.word = tokens[0];
      doc.rows.push_back(std::move(row));
    }
  }
}

std::string normalizeEnWord(std::string_view raw) {
  // Strip leading and trailing non-ASCII-letter characters (punctuation/quotes/brackets).
  std::size_t start = 0;
  while (start < raw.size() && !((raw[start] >= 'a' && raw[start] <= 'z') || (raw[start] >= 'A' && raw[start] <= 'Z'))) {
    ++start;
  }
  std::size_t end = raw.size();
  while (end > start && !((raw[end - 1] >= 'a' && raw[end - 1] <= 'z') || (raw[end - 1] >= 'A' && raw[end - 1] <= 'Z'))) {
    --end;
  }
  if (start >= end) return {};
  std::string out;
  out.reserve(end - start);
  for (std::size_t i = start; i < end; ++i) {
    const char c = raw[i];
    if (c >= 'A' && c <= 'Z') {
      out.push_back(static_cast<char>(c - 'A' + 'a'));
    } else if (c >= 'a' && c <= 'z') {
      out.push_back(c);
    } else {
      // Non-letter inside token (digits/symbols) -> reject as invalid English typing token.
      return {};
    }
  }
  return out;
}

std::string normalizeZhWord(std::string_view raw) {
  // Keep only CJK characters for Chinese typing entries.
  const std::u32string cps = decodeUtf8(raw);
  std::string out;
  out.reserve(raw.size());
  for (const char32_t cp : cps) {
    if (isCjkCodepoint(cp)) {
      appendUtf8(out, cp);
    }
  }
  return out;
}

std::string joinSyllables(const std::vector<std::string>& syllables) {
  std::string out;
  for (std::size_t i = 0; i < syllables.size(); ++i) {
    if (i > 0) out.push_back(' ');
    out += syllables[i];
  }
  return out;
}

struct MergedEntry {
  std::size_t firstLineNo = 0;
  std::string text;
  std::string pinyin;
  std::vector<std::string> syllables;
  double count = 0.0;
  std::string note;
};

struct ReferenceFreqTables {
  std::unordered_set<std::string> enRefBigrams;
  std::map<std::string, double> zhGeneralSyllableFreq;

  ReferenceFreqTables() {
    // Built-in English reference bigrams from WordBank words.
    const auto& enWords = WordBank::instance().words();
    for (const auto& w : enWords) {
      for (std::size_t i = 1; i < w.size(); ++i) {
        if (isLowerLetter(w[i - 1]) && isLowerLetter(w[i])) {
          enRefBigrams.insert(w.substr(i - 1, 2));
        }
      }
    }

    // Built-in Chinese general syllable frequencies (per 1,000 characters) from ZhWordBank.
    const auto& zhEntries = ZhWordBank::instance().entries();
    std::map<std::string, double> weightedCounts;
    double totalWeightedChars = 0.0;
    for (std::size_t idx = 0; idx < zhEntries.size(); ++idx) {
      const double w = ZhWordBank::instance().wordFreqWeight(static_cast<int>(idx));
      for (const auto& syl : zhEntries[idx].syllables) {
        weightedCounts[syl] += w;
        totalWeightedChars += w;
      }
    }
    for (const auto& entry : weakkey::v3::kSyllables) {
      const std::string syl(entry.syllable);
      const auto it = weightedCounts.find(syl);
      if (it != weightedCounts.end() && totalWeightedChars > 0.0) {
        zhGeneralSyllableFreq[syl] = 1000.0 * it->second / totalWeightedChars;
      } else {
        zhGeneralSyllableFreq[syl] = kZeroOccurrenceFloorFreq;
      }
    }
  }
};

const ReferenceFreqTables& referenceFreqTables() {
  static const ReferenceFreqTables tables;
  return tables;
}

struct DecodedBankEntry {
  std::string text;
  std::string pinyin;
  std::vector<std::string> syllables;
  double count = 1.0;
  std::string note;
};

std::optional<DecodedBankEntry> decodeWordBankEntry(const WordBankEntry& raw) {
  Value obj;
  try {
    obj = weakkey::storage::json::parse(raw.json);
  } catch (...) {
    return std::nullopt;
  }
  if (!obj.object()) return std::nullopt;
  DecodedBankEntry entry;
  if (const auto* t = obj.find("text"); t && t->string()) {
    entry.text = *t->string();
  } else if (const auto* w = obj.find("word"); w && w->string()) {
    entry.text = *w->string();
  } else if (const auto* alias=obj.find("w"); alias && alias->string()) {
    entry.text=*alias->string();
  } else {
    return std::nullopt;
  }
  if (const auto* py = obj.find("pinyin"); py && py->string()) {
    entry.pinyin = normalizePinyinReading(*py->string());
  }
  if (const auto* syls = obj.find("syllables"); syls && syls->array()) {
    for (const auto& s : *syls->array()) {
      if (s.string() && !s.string()->empty()) {
        entry.syllables.push_back(*s.string());
      }
    }
  }
  if (entry.syllables.empty() && !entry.pinyin.empty()) {
    entry.syllables = splitWhitespace(entry.pinyin);
  }
  if (entry.pinyin.empty() && !entry.syllables.empty()) {
    entry.pinyin = joinSyllables(entry.syllables);
  }
  if (const auto* c = obj.find("count"); c && c->isNumber() && c->number() > 0.0) {
    entry.count = c->number();
  } else if (const auto* w = obj.find("weight"); w && w->isNumber() && w->number() > 0.0) {
    entry.count = w->number();
  }
  if (const auto* n = obj.find("note"); n && n->string()) {
    entry.note = *n->string();
  }
  return entry;
}

std::string sanitizeTsvField(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (const char c : s) {
    if (c == '\t' || c == '\r' || c == '\n') {
      out.push_back(' ');
    } else {
      out.push_back(c);
    }
  }
  return out;
}

std::string escapeCsvCell(std::string_view raw, bool protectFormula) {
  std::string cell(raw);
  if (protectFormula && !cell.empty()) {
    const char first = cell.front();
    if (first == '=' || first == '+' || first == '-' || first == '@' || first == '\t' || first == '\r') {
      cell.insert(cell.begin(), '\'');
    }
  }
  bool needsQuote = false;
  for (const char c : cell) {
    if (c == ',' || c == '"' || c == '\r' || c == '\n') {
      needsQuote = true;
      break;
    }
  }
  if (!needsQuote) return cell;
  std::string out;
  out.reserve(cell.size() + 4u);
  out.push_back('"');
  for (const char c : cell) {
    if (c == '"') out.push_back('"');
    out.push_back(c);
  }
  out.push_back('"');
  return out;
}

} // namespace

std::string_view toString(WordlistFormat format) noexcept {
  switch (format) {
    case WordlistFormat::Unknown: return "unknown";
    case WordlistFormat::WeakkeyPackJson: return "wkpack_json";
    case WordlistFormat::QwertyLearnerJson: return "qwerty_learner_json";
    case WordlistFormat::WeakkeyTsv: return "weakkey_tsv";
    case WordlistFormat::AnkiText: return "anki_text";
    case WordlistFormat::Csv: return "csv";
    case WordlistFormat::Txt: return "txt";
  }
  return "unknown";
}

std::string_view toString(ExportFormat format) noexcept {
  switch (format) {
    case ExportFormat::Tsv: return "tsv";
    case ExportFormat::CsvBom: return "csv_bom";
    case ExportFormat::PackJson: return "wkpack_json";
  }
  return "tsv";
}

std::string sha256Hex(std::string_view input) {
  std::array<std::uint32_t, 8> h = {
      0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
      0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
  };

  const std::uint64_t bitLen = static_cast<std::uint64_t>(input.size()) * 8ull;
  std::vector<std::uint8_t> msg(input.begin(), input.end());
  msg.push_back(0x80u);
  while ((msg.size() % 64u) != 56u) {
    msg.push_back(0x00u);
  }
  for (int i = 7; i >= 0; --i) {
    msg.push_back(static_cast<std::uint8_t>((bitLen >> (i * 8)) & 0xffu));
  }

  std::array<std::uint32_t, 64> w{};
  for (std::size_t off = 0; off < msg.size(); off += 64u) {
    for (std::size_t i = 0; i < 16u; ++i) {
      w[i] = (static_cast<std::uint32_t>(msg[off + i * 4]) << 24u) |
             (static_cast<std::uint32_t>(msg[off + i * 4 + 1]) << 16u) |
             (static_cast<std::uint32_t>(msg[off + i * 4 + 2]) << 8u) |
             static_cast<std::uint32_t>(msg[off + i * 4 + 3]);
    }
    for (std::size_t i = 16u; i < 64u; ++i) {
      const std::uint32_t s0 = rotr32(w[i - 15], 7u) ^ rotr32(w[i - 15], 18u) ^ (w[i - 15] >> 3u);
      const std::uint32_t s1 = rotr32(w[i - 2], 17u) ^ rotr32(w[i - 2], 19u) ^ (w[i - 2] >> 10u);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
    std::uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
    for (std::size_t i = 0; i < 64u; ++i) {
      const std::uint32_t S1 = rotr32(e, 6u) ^ rotr32(e, 11u) ^ rotr32(e, 25u);
      const std::uint32_t ch = (e & f) ^ ((~e) & g);
      const std::uint32_t temp1 = hh + S1 + ch + kSha256K[i] + w[i];
      const std::uint32_t S0 = rotr32(a, 2u) ^ rotr32(a, 13u) ^ rotr32(a, 22u);
      const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
      const std::uint32_t temp2 = S0 + maj;
      hh = g;
      g = f;
      f = e;
      e = d + temp1;
      d = c;
      c = b;
      b = a;
      a = temp1 + temp2;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
    h[5] += f;
    h[6] += g;
    h[7] += hh;
  }

  static constexpr char kHex[] = "0123456789abcdef";
  std::string out;
  out.reserve(64u);
  for (const std::uint32_t word : h) {
    for (int shift = 28; shift >= 0; shift -= 4) {
      out.push_back(kHex[(word >> shift) & 0xfu]);
    }
  }
  return out;
}

std::string computeWordBankHash(
    int formatVersion,
    std::string_view lang,
    std::string_view kind,
    int normalizerVersion,
    int tokenizerVersion,
    const std::vector<CanonicalHashEntry>& entries) {
  std::vector<CanonicalHashEntry> sorted = entries;
  std::sort(sorted.begin(), sorted.end(), [](const CanonicalHashEntry& a, const CanonicalHashEntry& b) {
    if (a.text != b.text) return a.text < b.text;
    if (a.normalizedReading != b.normalizedReading) return a.normalizedReading < b.normalizedReading;
    return a.count < b.count;
  });

  std::string payload;
  payload.reserve(64u + sorted.size() * 24u);
  payload += std::to_string(formatVersion);
  payload.push_back('|');
  payload.append(lang);
  payload.push_back('|');
  payload.append(kind);
  payload.push_back('|');
  payload += std::to_string(normalizerVersion);
  payload.push_back('|');
  payload += std::to_string(tokenizerVersion);
  payload.push_back('\n');

  for (const auto& e : sorted) {
    payload += std::to_string(e.text.size());
    payload.push_back('|');
    payload += e.text;
    payload.push_back('|');
    payload += e.normalizedReading;
    payload.push_back('|');
    payload += formatCanonicalCount(e.count);
    payload.push_back('\n');
  }

  return "sha256:" + sha256Hex(payload);
}

std::string normalizePinyinReading(std::string_view raw) {
  const std::u32string cps = decodeUtf8(raw);
  std::vector<std::string> syllables;
  std::string current;

  auto flush = [&]() {
    if (!current.empty()) {
      syllables.push_back(std::move(current));
      current.clear();
    }
  };

  for (const char32_t cp : cps) {
    if (cp >= U'A' && cp <= U'Z') {
      current.push_back(static_cast<char>(cp - U'A' + U'a'));
    } else if (cp >= U'a' && cp <= U'z') {
      current.push_back(static_cast<char>(cp));
    } else if (cp >= U'0' && cp <= U'5') {
      // Strip tone digits; also end syllable if a tone digit is glued between syllables (e.g. "zhong1guo2").
      flush();
    } else if (cp == U' ' || cp == U'\t' || cp == U'\'' || cp == 0x2019u || cp == U',' || cp == U'/' || cp == U'-') {
      flush();
    } else if (cp == 0x00fcu || cp == 0x00dcu || (cp >= 0x01d5u && cp <= 0x01dcu)) {
      current.push_back('v');
    } else if (cp == 0x0100u || cp == 0x0101u || cp == 0x00c1u || cp == 0x00e1u ||
               cp == 0x01cdu || cp == 0x01ceu || cp == 0x00c0u || cp == 0x00e0u) {
      current.push_back('a');
    } else if (cp == 0x0112u || cp == 0x0113u || cp == 0x00c9u || cp == 0x00e9u ||
               cp == 0x011au || cp == 0x011bu || cp == 0x00c8u || cp == 0x00e8u) {
      current.push_back('e');
    } else if (cp == 0x012au || cp == 0x012bu || cp == 0x00cdu || cp == 0x00edu ||
               cp == 0x01cfu || cp == 0x01d0u || cp == 0x00ccu || cp == 0x00ecu) {
      current.push_back('i');
    } else if (cp == 0x014cu || cp == 0x014du || cp == 0x00d3u || cp == 0x00f3u ||
               cp == 0x01d1u || cp == 0x01d2u || cp == 0x00d2u || cp == 0x00f2u) {
      current.push_back('o');
    } else if (cp == 0x016au || cp == 0x016bu || cp == 0x00dau || cp == 0x00fau ||
               cp == 0x01d3u || cp == 0x01d4u || cp == 0x00d9u || cp == 0x00f9u) {
      current.push_back('u');
    } else if (cp == 0x0143u || cp == 0x0144u || cp == 0x0147u || cp == 0x0148u ||
               cp == 0x01f8u || cp == 0x01f9u) {
      current.push_back('n');
    } else if (cp == 0x1e3eu || cp == 0x1e3fu) {
      current.push_back('m');
    }
  }
  flush();
  return joinSyllables(syllables);
}

WordlistPreview parseWordlistPreview(std::string_view rawInput, const ParseOptions& options) {
  WordlistPreview preview;

  if (rawInput.size() > kMaxWordlistBytes) {
    preview.error = "input_exceeds_max_bytes";
    preview.skippedCount = 1;
    preview.skippedReasons.push_back({0, "input_exceeds_max_bytes"});
    return preview;
  }

  const std::string cleaned = preprocessText(rawInput);
  const auto lines = splitLinesWithNumbers(cleaned);

  ParsedDocument doc;
  if (!tryParseWeakkeyPackJson(cleaned, doc) &&
      !tryParseQwertyLearnerJson(cleaned, doc) &&
      !tryParseWeakkeyTsv(lines, doc) &&
      !tryParseAnkiText(lines, doc)) {
    if (looksLikeCsvInput(cleaned, lines)) {
      parseCsvDocument(cleaned, lines.size(), doc);
    } else {
      parseTxtOrExcelDocument(lines, doc);
    }
  }

  preview.detectedFormat = doc.format;
  preview.totalLines = doc.totalLines;
  preview.skippedReasons = std::move(doc.parseSkipped);
  preview.skippedCount = preview.skippedReasons.size();

  // Language detection: inspect first 50 non-empty raw entries.
  std::size_t inspected = 0;
  std::size_t cjkHits = 0;
  for (const auto& row : doc.rows) {
    const std::string trimmed = trimAscii(row.word);
    if (trimmed.empty()) continue;
    if (containsCjk(trimmed)) ++cjkHits;
    ++inspected;
    if (inspected >= 50u) break;
  }

  std::string lang = (inspected > 0u && cjkHits * 100u >= inspected * 30u) ? "zh" : "en";
  if (doc.headerLang == "en" || doc.headerLang == "zh") {
    lang = doc.headerLang;
  }
  if (options.overrideLang == "en" || options.overrideLang == "zh") {
    lang = options.overrideLang;
  }
  preview.detectedLang = lang;

  // Normalize, validate, enforce limits, and deduplicate entries.
  std::vector<MergedEntry> merged;
  merged.reserve(std::min<std::size_t>(doc.rows.size(), kMaxWordlistEntries));
  std::unordered_map<std::string, std::size_t> keyToIndex;
  keyToIndex.reserve(std::min<std::size_t>(doc.rows.size(), kMaxWordlistEntries));

  std::size_t totalOccurrencesM = 0;
  std::set<std::string> distinctExplicitWeights;

  for (const auto& row : doc.rows) {
    const std::string rawWord = trimAscii(row.word);
    if (rawWord.empty()) {
      ++preview.skippedCount;
      preview.skippedReasons.push_back({row.lineNo, "empty_entry"});
      continue;
    }

    const std::string normWord = (lang == "zh") ? normalizeZhWord(rawWord) : normalizeEnWord(rawWord);
    if (normWord.empty()) {
      ++preview.skippedCount;
      preview.skippedReasons.push_back({row.lineNo, lang == "zh" ? "no_cjk_chars" : "invalid_en_word"});
      continue;
    }

    const std::size_t cpCount = countCodepoints(normWord);
    if (cpCount > kMaxEntryCodepoints) {
      ++preview.skippedCount;
      preview.skippedReasons.push_back({row.lineNo, "exceeds_max_codepoints"});
      continue;
    }

    std::string normPy;
    if (lang == "zh" && !row.pinyin.empty()) {
      normPy = normalizePinyinReading(row.pinyin);
    }

    const double weight = row.weight.value_or(1.0);
    if (row.weight.has_value()) {
      distinctExplicitWeights.insert(formatCanonicalCount(*row.weight));
    }
    ++totalOccurrencesM;

    const std::string dedupKey = (lang == "zh" && !normPy.empty()) ? (normWord + "\x1f" + normPy) : normWord;
    const auto it = keyToIndex.find(dedupKey);
    if (it != keyToIndex.end()) {
      MergedEntry& existing = merged[it->second];
      existing.count += weight;
      if (existing.note.empty() && !row.note.empty()) existing.note = row.note;
      if (existing.pinyin.empty() && !normPy.empty()) existing.pinyin = normPy;
      ++preview.deduplicatedCount;
      continue;
    }

    if (merged.size() >= kMaxWordlistEntries) {
      ++preview.skippedCount;
      preview.skippedReasons.push_back({row.lineNo, "exceeds_max_entries"});
      continue;
    }

    MergedEntry entry;
    entry.firstLineNo = row.lineNo;
    entry.text = normWord;
    entry.pinyin = normPy;
    entry.count = weight;
    entry.note = trimAscii(row.note);
    keyToIndex.emplace(dedupKey, merged.size());
    merged.push_back(std::move(entry));
  }

  preview.hasExplicitWeights = distinctExplicitWeights.size() >= 2u;

  // Offline FMM annotation for Chinese entries without valid pre-annotated pinyin.
  std::vector<MergedEntry> cleanEntries;
  cleanEntries.reserve(merged.size());

  if (lang == "zh") {
    const auto& annotator = ZhFmmAnnotator::instance();
    for (std::size_t rawIdx = 0; rawIdx < merged.size(); ++rawIdx) {
      MergedEntry& item = merged[rawIdx];
      const std::u32string cps = decodeUtf8(item.text);

      bool preAnnotatedValid = false;
      if (!item.pinyin.empty()) {
        const auto syls = splitWhitespace(item.pinyin);
        if (syls.size() == cps.size()) {
          bool allValid = true;
          for (const auto& s : syls) {
            if (!weakkey::v3::lookupSyllable(s)) {
              allValid = false;
              break;
            }
          }
          if (allValid) {
            item.syllables = syls;
            item.pinyin = joinSyllables(syls);
            preAnnotatedValid = true;
          }
        }
      }

      if (!preAnnotatedValid) {
        const ZhFmmAnnotation ann = annotator.annotate(item.text);
        if (!ann.unmappedPositions.empty()) {
          UnmappedLineItem unmapped;
          unmapped.lineNo = item.firstLineNo;
          unmapped.entryIndex = rawIdx;
          unmapped.word = item.text;
          unmapped.unmappedCharIndices = ann.unmappedPositions;
          preview.unmappedLines.push_back(std::move(unmapped));
          ++preview.skippedCount;
          preview.skippedReasons.push_back({item.firstLineNo, "unmapped_hanzi"});
          continue;
        }

        std::vector<std::string> syls = ann.syllables;
        const std::size_t cleanIdx = cleanEntries.size();

        for (const auto& amb : ann.ambiguousPositions) {
          std::optional<std::string> chosen;
          const std::string wordPosKey = item.text + "@" + std::to_string(amb.index);
          const std::string idxPosKey = std::to_string(cleanIdx) + ":" + std::to_string(amb.index);
          const std::string rawIdxPosKey = std::to_string(rawIdx) + ":" + std::to_string(amb.index);

          if (const auto ov = options.polyphoneOverrides.find(wordPosKey); ov != options.polyphoneOverrides.end()) {
            chosen = normalizePinyinReading(ov->second);
          } else if (const auto ov2 = options.polyphoneOverrides.find(idxPosKey); ov2 != options.polyphoneOverrides.end()) {
            chosen = normalizePinyinReading(ov2->second);
          } else if (const auto ov3 = options.polyphoneOverrides.find(rawIdxPosKey); ov3 != options.polyphoneOverrides.end()) {
            chosen = normalizePinyinReading(ov3->second);
          } else if (const auto ov4 = options.polyphoneOverrides.find(amb.character); ov4 != options.polyphoneOverrides.end()) {
            chosen = normalizePinyinReading(ov4->second);
          }

          if (chosen && !chosen->empty() && weakkey::v3::lookupSyllable(*chosen)) {
            if (amb.index < syls.size()) {
              syls[amb.index] = *chosen;
            }
          } else {
            AmbiguousPolyphoneItem ambItem;
            ambItem.entryIndex = cleanIdx;
            ambItem.word = item.text;
            ambItem.charIndex = amb.index;
            ambItem.occurrenceCount = std::max(1, static_cast<int>(std::llround(item.count)));
            ambItem.recommendedPinyin = amb.defaultSyllable;
            ambItem.candidates = amb.candidates;
            preview.ambiguousItems.push_back(std::move(ambItem));
          }
        }

        item.syllables = std::move(syls);
        item.pinyin = joinSyllables(item.syllables);
      }

      cleanEntries.push_back(std::move(item));
    }
  } else {
    cleanEntries = std::move(merged);
  }

  // Kind detection: list vs corpus.
  const std::size_t uniqueU = cleanEntries.size();
  const double repeatRatio = totalOccurrencesM > 0u
      ? (1.0 - static_cast<double>(uniqueU) / static_cast<double>(totalOccurrencesM))
      : 0.0;
  const double avgWordsPerLine = doc.nonEmptyLineCount > 0u
      ? (static_cast<double>(doc.rawTokenCountForAvg) / static_cast<double>(doc.nonEmptyLineCount))
      : 0.0;
  const bool proseLike = hasSentencePunctuation(cleaned) && avgWordsPerLine >= 6.0;

  std::string kind = "list";
  if (doc.forceListKind) {
    kind = "list";
  } else if (doc.headerKind == "list" || doc.headerKind == "corpus") {
    kind = doc.headerKind;
  } else if (preview.hasExplicitWeights || (totalOccurrencesM >= 80u && repeatRatio >= 0.20) || proseLike) {
    kind = "corpus";
  }
  if (options.overrideKind == "list" || options.overrideKind == "corpus") {
    kind = options.overrideKind;
  }
  preview.detectedKind = kind;

  // Coverage ratio & token count & WordBankEntry serialization.
  std::vector<CanonicalHashEntry> hashEntries;
  hashEntries.reserve(cleanEntries.size());
  preview.wordBankRecord.entries.reserve(cleanEntries.size());

  double tokenCountAccum = 0.0;
  std::size_t bytesAccum = 0;

  if (lang == "en") {
    const auto& refBigrams = referenceFreqTables().enRefBigrams;
    std::unordered_set<std::string> coveredBigrams;
    for (const auto& e : cleanEntries) {
      tokenCountAccum += e.count;
      for (std::size_t i = 1; i < e.text.size(); ++i) {
        const std::string bg = e.text.substr(i - 1, 2);
        if (refBigrams.find(bg) != refBigrams.end()) {
          coveredBigrams.insert(bg);
        }
      }
      Value::Object obj;
      obj["text"] = e.text;
      obj["count"] = e.count;
      if (!e.note.empty()) obj["note"] = e.note;
      std::string jsonStr = weakkey::storage::json::stringify(Value(std::move(obj)));
      bytesAccum += jsonStr.size();
      preview.wordBankRecord.entries.push_back(WordBankEntry{std::move(jsonStr)});
      hashEntries.push_back(CanonicalHashEntry{e.text, "", e.count});
    }
    preview.coverageRatio = refBigrams.empty()
        ? 0.0
        : std::min(1.0, static_cast<double>(coveredBigrams.size()) / static_cast<double>(refBigrams.size()));
  } else {
    std::array<bool, weakkey::v3::kQuanpinDimCount> coveredDims{};
    for (const auto& e : cleanEntries) {
      tokenCountAccum += static_cast<double>(e.syllables.size()) * e.count;
      for (const auto& syl : e.syllables) {
        if (const auto* info = weakkey::v3::lookupSyllable(syl)) {
          if (info->initialId <= weakkey::v3::kZeroInitialId) {
            coveredDims[info->initialId] = true;
          }
          const std::size_t finSlot = static_cast<std::size_t>(weakkey::v3::kInitialCount) + 1u + info->finalId;
          if (finSlot < coveredDims.size()) {
            coveredDims[finSlot] = true;
          }
        }
      }
      Value::Object obj;
      obj["text"] = e.text;
      obj["pinyin"] = e.pinyin;
      Value::Array sylArr;
      sylArr.reserve(e.syllables.size());
      for (const auto& s : e.syllables) sylArr.emplace_back(s);
      obj["syllables"] = Value(std::move(sylArr));
      obj["count"] = e.count;
      if (!e.note.empty()) obj["note"] = e.note;
      std::string jsonStr = weakkey::storage::json::stringify(Value(std::move(obj)));
      bytesAccum += jsonStr.size();
      preview.wordBankRecord.entries.push_back(WordBankEntry{std::move(jsonStr)});
      hashEntries.push_back(CanonicalHashEntry{e.text, e.pinyin, e.count});
    }
    std::size_t dimHits = 0;
    for (const bool hit : coveredDims) {
      if (hit) ++dimHits;
    }
    preview.coverageRatio = static_cast<double>(dimHits) / static_cast<double>(weakkey::v3::kQuanpinDimCount);
  }

  preview.validEntries = cleanEntries.size();
  preview.estimatedBytes = bytesAccum;
  preview.bankHash = computeWordBankHash(
      kWordlistFormatVersion,
      lang,
      kind,
      kWordlistNormalizerVersion,
      kWordlistTokenizerVersion,
      hashEntries);

  // Populate WordBankRecord.
  WordBankRecord& rec = preview.wordBankRecord;
  rec.hash = preview.bankHash;
  if (!options.bankId.empty()) {
    rec.id = options.bankId;
  } else if (!doc.headerId.empty()) {
    rec.id = doc.headerId;
  } else {
    // preview.bankHash starts with "sha256:" (7 bytes).
    rec.id = "bank-" + preview.bankHash.substr(7u, 12u);
  }
  if (!options.name.empty()) {
    rec.name = options.name;
  } else if (!doc.headerName.empty()) {
    rec.name = doc.headerName;
  } else {
    rec.name = "Untitled Wordlist";
  }
  rec.lang = lang;
  rec.kind = kind;
  rec.revision = std::max(1, doc.headerRevision);
  rec.createdAt = options.createdAtMs;
  rec.normalizerVersion = kWordlistNormalizerVersion;
  rec.tokenizerVersion = kWordlistTokenizerVersion;
  rec.tokenCount = static_cast<int>(std::llround(std::min<double>(tokenCountAccum, 2147483647.0)));
  if (options.freqMode == "general" || options.freqMode == "auto" || options.freqMode == "bank_only") {
    rec.freqMode = options.freqMode;
  } else if (doc.headerFreqMode == "general" || doc.headerFreqMode == "auto" || doc.headerFreqMode == "bank_only") {
    rec.freqMode = doc.headerFreqMode;
  } else {
    rec.freqMode = "general";
  }
  rec.sandbox = options.sandbox;

  return preview;
}

EffectiveFrequencyResult computeEffectiveFrequencies(
    const WordBankRecord& bank,
    std::string_view requestedMode,
    std::optional<bool> hasExplicitWeightsOverride) {
  EffectiveFrequencyResult res;
  res.provenance.sourceName = bank.name;

  std::string mode = requestedMode.empty() ? bank.freqMode : std::string(requestedMode);
  if (mode != "general" && mode != "auto" && mode != "bank_only") {
    mode = "general";
  }

  std::vector<DecodedBankEntry> decoded;
  decoded.reserve(bank.entries.size());
  std::set<std::string> distinctWeights;
  double totalTokens = 0.0;

  for (const auto& rawEntry : bank.entries) {
    const auto d = decodeWordBankEntry(rawEntry);
    if (!d) continue;
    distinctWeights.insert(formatCanonicalCount(d->count));
    if (bank.lang == "zh") {
      totalTokens += static_cast<double>(d->syllables.size()) * d->count;
    } else {
      totalTokens += d->count;
    }
    decoded.push_back(*d);
  }

  const int tokenCount = (totalTokens > 0.0)
      ? static_cast<int>(std::llround(totalTokens))
      : bank.tokenCount;
  res.provenance.tokenCount = tokenCount;

  const bool hasExplicitWeights = hasExplicitWeightsOverride.value_or(distinctWeights.size() >= 2u);
  const bool isUnweightedList = (bank.kind == "list" && !hasExplicitWeights);
  res.provenance.bankOnlyAllowed = !isUnweightedList && tokenCount > 0;

  // Build general language frequencies and bank empirical frequencies.
  std::map<std::string, double> generalFreq;
  std::map<std::string, double> bankUnitCounts;

  if (bank.lang == "zh") {
    generalFreq = referenceFreqTables().zhGeneralSyllableFreq;
    for (const auto& entry : decoded) {
      for (const auto& syl : entry.syllables) {
        bankUnitCounts[syl] += entry.count;
        if (generalFreq.find(syl) == generalFreq.end()) {
          generalFreq[syl] = kZeroOccurrenceFloorFreq;
        }
      }
    }
  } else {
    const auto& enBank = WordBank::instance();
    for (const auto& bg : referenceFreqTables().enRefBigrams) {
      generalFreq[bg] = enBank.bigramFrequency(bg);
    }
    for (const auto& entry : decoded) {
      for (std::size_t i = 1; i < entry.text.size(); ++i) {
        if (isLowerLetter(entry.text[i - 1]) && isLowerLetter(entry.text[i])) {
          const std::string bg = entry.text.substr(i - 1, 2);
          bankUnitCounts[bg] += entry.count;
          if (generalFreq.find(bg) == generalFreq.end()) {
            generalFreq[bg] = enBank.bigramFrequency(bg);
          }
        }
      }
    }
  }

  if (mode == "general" || tokenCount <= 0 ||
      (mode == "auto" && isUnweightedList) ||
      (mode == "bank_only" && isUnweightedList)) {
    res.provenance.effectiveMode = "general";
    res.lambda = 0.0;
    res.provenance.shrinkagePct = 0.0;
    res.frequencies = std::move(generalFreq);
    return res;
  }

  if (mode == "bank_only") {
    res.provenance.effectiveMode = "bank_only";
    res.lambda = 1.0;
    res.provenance.shrinkagePct = 100.0;
    const double denom = static_cast<double>(tokenCount);
    for (const auto& [unit, langF] : generalFreq) {
      (void)langF;
      const auto it = bankUnitCounts.find(unit);
      if (it != bankUnitCounts.end() && it->second > 0.0) {
        res.frequencies[unit] = 1000.0 * it->second / denom;
      } else {
        res.frequencies[unit] = kZeroOccurrenceFloorFreq;
      }
    }
    return res;
  }

  // mode == "auto" with shrinkage tau = 5000.
  res.provenance.effectiveMode = "auto";
  const double n = static_cast<double>(tokenCount);
  const double lambda = n / (n + kShrinkageTau);
  res.lambda = lambda;
  res.provenance.shrinkagePct = lambda * 100.0;
  for (const auto& [unit, langF] : generalFreq) {
    const auto it = bankUnitCounts.find(unit);
    const double bankF = (it != bankUnitCounts.end() && it->second > 0.0)
        ? (1000.0 * it->second / n)
        : 0.0;
    res.frequencies[unit] = (1.0 - lambda) * langF + lambda * bankF;
  }
  return res;
}

std::string exportWordBankTsv(const WordBankRecord& bank) {
  std::string out;
  out.reserve(256u + bank.entries.size() * 32u);
  const bool isZh = (bank.lang == "zh");
  out += "#! weakkey-wordlist 1\n";
  out += "# name: " + sanitizeTsvField(bank.name.empty() ? "Untitled Wordlist" : bank.name) + "\n";
  out += "# lang: " + (isZh ? std::string("zh") : std::string("en")) + "\n";
  out += "# kind: " + (bank.kind == "corpus" ? std::string("corpus") : std::string("list")) + "\n";
  out += "# version: " + std::to_string(std::max(1, bank.revision)) + "\n";
  out += isZh ? "# columns: word,pinyin,weight,note\n" : "# columns: word,weight,note\n";

  for (const auto& rawEntry : bank.entries) {
    const auto d = decodeWordBankEntry(rawEntry);
    if (!d) continue;
    out += sanitizeTsvField(d->text);
    out.push_back('\t');
    if (isZh) {
      out += sanitizeTsvField(d->pinyin);
      out.push_back('\t');
    }
    out += formatCanonicalCount(d->count);
    if (!d->note.empty()) {
      out.push_back('\t');
      out += sanitizeTsvField(d->note);
    }
    out.push_back('\n');
  }
  return out;
}

std::string exportWordBankCsvBom(const WordBankRecord& bank) {
  std::string out;
  out.reserve(256u + bank.entries.size() * 36u);
  // UTF-8 BOM (3 bytes: EF BB BF).
  out.append("\xef\xbb\xbf", 3u);
  const bool isZh = (bank.lang == "zh");
  out += isZh ? "word,pinyin,weight,note\r\n" : "word,weight,note\r\n";

  for (const auto& rawEntry : bank.entries) {
    const auto d = decodeWordBankEntry(rawEntry);
    if (!d) continue;
    out += escapeCsvCell(d->text, true);
    out.push_back(',');
    if (isZh) {
      out += escapeCsvCell(d->pinyin, true);
      out.push_back(',');
    }
    out += escapeCsvCell(formatCanonicalCount(d->count), false);
    out.push_back(',');
    out += escapeCsvCell(d->note, true);
    out += "\r\n";
  }
  return out;
}

std::string exportWordBankPackJson(const WordBankRecord& bank) {
  Value::Object meta;
  meta["id"] = bank.id;
  meta["hash"] = bank.hash;
  meta["name"] = bank.name;
  meta["lang"] = bank.lang;
  meta["kind"] = bank.kind;
  meta["revision"] = bank.revision;
  meta["normalizerVersion"] = bank.normalizerVersion;
  meta["tokenizerVersion"] = bank.tokenizerVersion;
  meta["tokenCount"] = bank.tokenCount;
  meta["freqMode"] = bank.freqMode;

  Value::Array entries;
  entries.reserve(bank.entries.size());
  for (const auto& rawEntry : bank.entries) {
    const auto d = decodeWordBankEntry(rawEntry);
    if (!d) continue;
    Value::Object obj;
    obj["text"] = d->text;
    if (!d->pinyin.empty()) obj["pinyin"] = d->pinyin;
    obj["weight"] = d->count;
    if (!d->note.empty()) obj["note"] = d->note;
    entries.emplace_back(std::move(obj));
  }

  Value::Object root;
  root["format"] = "weakkey-pack";
  root["version"] = kWordlistFormatVersion;
  root["meta"] = Value(std::move(meta));
  root["entries"] = Value(std::move(entries));
  return weakkey::storage::json::stringify(Value(std::move(root)), 2);
}

std::string exportBuiltinTemplate(std::string_view lang, ExportFormat format) {
  WordBankRecord bank;
  const bool isZh = (lang == "zh");
  bank.lang = isZh ? "zh" : "en";
  bank.kind = "list";
  bank.name = isZh ? "WeakKey Builtin Chinese" : "WeakKey Builtin English";
  bank.revision = 1;
  bank.normalizerVersion = kWordlistNormalizerVersion;
  bank.tokenizerVersion = kWordlistTokenizerVersion;
  bank.freqMode = "general";

  std::vector<CanonicalHashEntry> hashEntries;
  int tokenCount = 0;

  if (isZh) {
    const auto& zhEntries = ZhWordBank::instance().entries();
    bank.entries.reserve(zhEntries.size());
    hashEntries.reserve(zhEntries.size());
    for (const auto& e : zhEntries) {
      Value::Object obj;
      obj["text"] = e.word;
      obj["pinyin"] = e.pinyin;
      obj["count"] = 1;
      bank.entries.push_back(WordBankEntry{weakkey::storage::json::stringify(Value(std::move(obj)))});
      hashEntries.push_back(CanonicalHashEntry{e.word, e.pinyin, 1.0});
      tokenCount += static_cast<int>(e.syllables.size());
    }
  } else {
    const auto& enWords = WordBank::instance().words();
    bank.entries.reserve(enWords.size());
    hashEntries.reserve(enWords.size());
    for (const auto& w : enWords) {
      Value::Object obj;
      obj["text"] = w;
      obj["count"] = 1;
      bank.entries.push_back(WordBankEntry{weakkey::storage::json::stringify(Value(std::move(obj)))});
      hashEntries.push_back(CanonicalHashEntry{w, "", 1.0});
      ++tokenCount;
    }
  }

  bank.tokenCount = tokenCount;
  bank.hash = computeWordBankHash(
      kWordlistFormatVersion,
      bank.lang,
      bank.kind,
      bank.normalizerVersion,
      bank.tokenizerVersion,
      hashEntries);
  bank.id = isZh ? "builtin-zh" : "builtin-en";

  switch (format) {
    case ExportFormat::Tsv: return exportWordBankTsv(bank);
    case ExportFormat::CsvBom: return exportWordBankCsvBom(bank);
    case ExportFormat::PackJson: return exportWordBankPackJson(bank);
  }
  return exportWordBankTsv(bank);
}

} // namespace weakkey::core

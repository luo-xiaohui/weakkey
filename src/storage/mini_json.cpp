#include "storage/mini_json.hpp"

#include <charconv>
#include <cmath>
#include <cstdlib>
#include <locale.h>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace weakkey::storage::json {
namespace {

constexpr std::size_t kMaxDepth = 256;
constexpr bool isDigit(char c) { return c >= '0' && c <= '9'; }

class NumericLocale {
 public:
  NumericLocale() {
#ifdef _WIN32
    locale_ = _create_locale(LC_NUMERIC, "C");
#else
    locale_ = newlocale(LC_NUMERIC_MASK, "C", nullptr);
#endif
    if (!locale_) throw std::runtime_error("Cannot create the JSON numeric locale");
  }

  ~NumericLocale() {
#ifdef _WIN32
    _free_locale(locale_);
#else
    freelocale(locale_);
#endif
  }

  NumericLocale(const NumericLocale&) = delete;
  NumericLocale& operator=(const NumericLocale&) = delete;

  double parse(const char* text, char** end) const {
#ifdef _WIN32
    return _strtod_l(text, end, locale_);
#else
    return strtod_l(text, end, locale_);
#endif
  }

 private:
#ifdef _WIN32
  _locale_t locale_;
#else
  locale_t locale_;
#endif
};

// Return the byte count of a valid UTF-8 scalar at offset, or zero.
std::size_t utf8Length(std::string_view text, std::size_t offset) {
  const auto first = static_cast<unsigned char>(text[offset]);
  if (first <= 0x7F) return 1;
  if (first < 0xC2 || first > 0xF4) return 0;
  const std::size_t size = first < 0xE0 ? 2 : first < 0xF0 ? 3 : 4;
  if (size > text.size() - offset) return 0;
  const auto second = static_cast<unsigned char>(text[offset + 1]);
  if ((first == 0xE0 && second < 0xA0) || (first == 0xED && second >= 0xA0) ||
      (first == 0xF0 && second < 0x90) || (first == 0xF4 && second >= 0x90)) return 0;
  for (std::size_t i = 1; i < size; ++i) {
    if ((static_cast<unsigned char>(text[offset + i]) & 0xC0) != 0x80) return 0;
  }
  return size;
}

void appendUtf8(std::string& out, unsigned value) {
  if (value <= 0x7F) {
    out.push_back(static_cast<char>(value));
    return;
  }
  const unsigned count = value <= 0x7FF ? 2 : value <= 0xFFFF ? 3 : 4;
  constexpr unsigned prefixes[] = {0, 0, 0xC0, 0xE0, 0xF0};
  out.push_back(static_cast<char>(prefixes[count] | (value >> (6 * (count - 1)))));
  for (unsigned i = count - 1; i > 0; --i) {
    out.push_back(static_cast<char>(0x80 | ((value >> (6 * (i - 1))) & 0x3F)));
  }
}

class Parser {
 public:
  Parser(std::string_view text, const ArrayGuard& guard, bool strict) : text_(text), guard_(guard), strict_(strict) {}

  Value read() {
    if (text_.starts_with("\xEF\xBB\xBF")) pos_ = 3;
    auto result = readValue(0);
    skipWhitespace();
    if (pos_ != text_.size()) fail("trailing input");
    return result;
  }

 private:
  [[noreturn]] void fail(std::string_view reason) const {
    throw std::runtime_error("JSON at byte " + std::to_string(pos_) + ": " + std::string(reason));
  }

  char peek() const { return pos_ < text_.size() ? text_[pos_] : '\0'; }

  bool consume(char c) {
    if (pos_ == text_.size() || peek() != c) return false;
    ++pos_;
    return true;
  }

  void expect(char c) {
    if (!consume(c)) fail(std::string("expected '") + c + "'");
  }

  void skipWhitespace() {
    while (peek() == ' ' || peek() == '\t' || peek() == '\r' || peek() == '\n') ++pos_;
  }

  void literal(std::string_view token) {
    if (text_.substr(pos_, token.size()) != token) fail("invalid literal");
    pos_ += token.size();
  }

  Value readValue(std::size_t depth, std::string_view member = {}) {
    if (depth > kMaxDepth) fail("nesting limit exceeded");
    skipWhitespace();
    switch (peek()) {
      case 'n': literal("null"); return nullptr;
      case 't': literal("true"); return true;
      case 'f': literal("false"); return false;
      case '"': return readString();
      case '[': return readArray(depth, member);
      case '{': return readObject(depth);
      default:
        if (peek() == '-' || isDigit(peek())) return readNumber();
        fail("expected a value");
    }
  }

  Value readArray(std::size_t depth, std::string_view member) {
    expect('[');
    skipWhitespace();
    Value::Array result;
    if (consume(']')) return result;
    do {
      if (guard_) guard_(depth, member, result.size());
      result.push_back(readValue(depth + 1));
      skipWhitespace();
    } while (consume(','));
    expect(']');
    return result;
  }

  Value readObject(std::size_t depth) {
    expect('{');
    skipWhitespace();
    Value::Object result;
    if (consume('}')) return result;
    do {
      skipWhitespace();
      auto key = readString();
      if (strict_ && result.contains(key)) fail("duplicate key");
      skipWhitespace();
      expect(':');
      auto value = readValue(depth + 1, key);
      result.insert_or_assign(std::move(key), std::move(value));
      skipWhitespace();
    } while (consume(','));
    expect('}');
    return result;
  }

  unsigned readHex4() {
    unsigned result = 0;
    for (int i = 0; i < 4; ++i) {
      const char c = peek();
      unsigned digit = 0;
      if (isDigit(c)) digit = static_cast<unsigned>(c - '0');
      else if (c >= 'a' && c <= 'f') digit = static_cast<unsigned>(c - 'a' + 10);
      else if (c >= 'A' && c <= 'F') digit = static_cast<unsigned>(c - 'A' + 10);
      else fail("invalid Unicode escape");
      ++pos_;
      result = result * 16 + digit;
    }
    return result;
  }

  unsigned readCodePoint() {
    const unsigned first = readHex4();
    if (first >= 0xDC00 && first <= 0xDFFF) fail("unpaired low surrogate");
    if (first < 0xD800 || first > 0xDBFF) return first;
    expect('\\');
    expect('u');
    const unsigned second = readHex4();
    if (second < 0xDC00 || second > 0xDFFF) fail("unpaired high surrogate");
    return 0x10000 + ((first - 0xD800) << 10) + (second - 0xDC00);
  }

  std::string readString() {
    expect('"');
    std::string result;
    while (pos_ < text_.size()) {
      if (consume('"')) return result;
      if (consume('\\')) {
        switch (peek()) {
          case '"': result += '"'; ++pos_; break;
          case '\\': result += '\\'; ++pos_; break;
          case '/': result += '/'; ++pos_; break;
          case 'b': result += '\b'; ++pos_; break;
          case 'f': result += '\f'; ++pos_; break;
          case 'n': result += '\n'; ++pos_; break;
          case 'r': result += '\r'; ++pos_; break;
          case 't': result += '\t'; ++pos_; break;
          case 'u': ++pos_; appendUtf8(result, readCodePoint()); break;
          default: fail("invalid escape");
        }
        continue;
      }
      if (static_cast<unsigned char>(peek()) < 0x20) fail("unescaped control character");
      const auto size = utf8Length(text_, pos_);
      if (size == 0) fail("invalid UTF-8");
      result.append(text_.substr(pos_, size));
      pos_ += size;
    }
    fail("unterminated string");
  }

  void digits() {
    if (!isDigit(peek())) fail("expected a digit");
    while (isDigit(peek())) ++pos_;
  }

  Value readNumber() {
    const auto start = pos_;
    consume('-');
    if (!consume('0')) digits();
    bool integral = true;
    if (consume('.')) {
      integral = false;
      digits();
    }
    if (consume('e') || consume('E')) {
      integral = false;
      if (!consume('+')) consume('-');
      digits();
    }
    const auto first = text_.data() + start;
    const auto last = text_.data() + pos_;
    if (integral && text_.substr(start, pos_ - start) != "-0") {
      std::int64_t value = 0;
      if (std::from_chars(first, last, value).ec == std::errc{}) return value;
    }
    static const NumericLocale locale;
    const std::string token(first, last);
    char* end = nullptr;
    const double value = locale.parse(token.c_str(), &end);
    // Underflow can produce a subnormal or zero; both are representable.
    if (end != token.c_str() + token.size() || !std::isfinite(value)) fail("number out of range");
    return value;
  }

  std::string_view text_;
  const ArrayGuard& guard_;
  bool strict_;
  std::size_t pos_ = 0;
};

void writeString(std::string_view value, std::string& out) {
  constexpr std::string_view hex = "0123456789abcdef";
  out += '"';
  for (std::size_t i = 0; i < value.size();) {
    const auto c = static_cast<unsigned char>(value[i]);
    if (c >= 0x80) {
      const auto size = utf8Length(value, i);
      if (size == 0) throw std::runtime_error("Invalid UTF-8 in JSON string");
      out.append(value.substr(i, size));
      i += size;
      continue;
    }
    ++i;
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20) {
          out += "\\u00";
          out += hex[c >> 4];
          out += hex[c & 0x0F];
        } else {
          out += static_cast<char>(c);
        }
    }
  }
  out += '"';
}

void writeValue(const Value& value, std::string& out, int indent, std::size_t depth);

template <typename Container, typename Writer>
void writeContainer(const Container& items, std::string& out, int indent, std::size_t depth,
                    char open, char close, Writer writeItem) {
  out += open;
  bool first = true;
  for (const auto& item : items) {
    if (!first) out += ',';
    first = false;
    if (indent > 0) {
      out += '\n';
      out.append((depth + 1) * static_cast<std::size_t>(indent), ' ');
    }
    writeItem(item);
  }
  if (!first && indent > 0) {
    out += '\n';
    out.append(depth * static_cast<std::size_t>(indent), ' ');
  }
  out += close;
}

void writeValue(const Value& value, std::string& out, int indent, std::size_t depth) {
  if (depth > kMaxDepth) throw std::runtime_error("JSON nesting limit exceeded");
  if (const auto* v = value.boolean()) out += *v ? "true" : "false";
  else if (const auto* v = value.integer()) out += std::to_string(*v);
  else if (const auto* v = value.real()) out += std::isfinite(*v) ? formatNumber(*v) : "null";
  else if (const auto* v = value.string()) writeString(*v, out);
  else if (const auto* v = value.array()) {
    writeContainer(*v, out, indent, depth, '[', ']', [&](const Value& element) {
      writeValue(element, out, indent, depth + 1);
    });
  } else if (const auto* v = value.object()) {
    writeContainer(*v, out, indent, depth, '{', '}', [&](const auto& member) {
      writeString(member.first, out);
      out += ':';
      if (indent > 0) out += ' ';
      writeValue(member.second, out, indent, depth + 1);
    });
  } else out += "null";
}

} // namespace

double Value::number() const {
  if (const auto* value = integer()) return static_cast<double>(*value);
  return std::get<double>(data_);
}

const Value* Value::find(std::string_view key) const {
  const auto* members = object();
  if (!members) return nullptr;
  const auto it = members->find(key);
  return it == members->end() ? nullptr : &it->second;
}

Value parse(std::string_view text, const ArrayGuard& guard, bool strict) {
  return Parser(text, guard, strict).read();
}

std::string stringify(const Value& value, int indent) {
  std::string result;
  writeValue(value, result, indent, 0);
  return result;
}

std::string formatNumber(double number) {
  if (number == 0.0) return "0";
  if (!std::isfinite(number)) throw std::runtime_error("Cannot format a non-finite number");
  char buffer[64];
  // Scientific form supplies the shortest significant digits. Place the decimal
  // point using the same fixed/exponent cutoffs as JavaScript Number.toString.
  const auto converted = std::to_chars(buffer, buffer + sizeof(buffer), number,
                                       std::chars_format::scientific);
  if (converted.ec != std::errc{}) throw std::runtime_error("Cannot format JSON number");
  const std::string_view raw(buffer, converted.ptr);
  const auto e = raw.find('e');
  const auto left = raw.front() == '-' ? 1U : 0U;
  const auto mantissa = raw.substr(left, e - left);
  int exponent = 0;
  auto exponentText = raw.substr(e + 1);
  if (exponentText.starts_with('+')) exponentText.remove_prefix(1);
  std::from_chars(exponentText.data(), exponentText.data() + exponentText.size(), exponent);

  if (exponent < -6 || exponent >= 21) {
    return std::string(raw.substr(0, e + 1)) + (exponent >= 0 ? "+" : "") + std::to_string(exponent);
  }
  std::string digits;
  for (char c : mantissa) {
    if (c != '.') digits += c;
  }
  std::string result = left ? "-" : "";
  const int point = exponent + 1;
  if (point <= 0) {
    result += "0.";
    result.append(static_cast<std::size_t>(-point), '0');
    result += digits;
  } else if (const auto offset = static_cast<std::size_t>(point); offset >= digits.size()) {
    result += digits;
    result.append(offset - digits.size(), '0');
  } else {
    result += digits.substr(0, offset);
    result += '.';
    result += digits.substr(offset);
  }
  return result;
}

} // namespace weakkey::storage::json

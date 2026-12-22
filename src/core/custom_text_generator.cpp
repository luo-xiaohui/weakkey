#include "core/custom_text_generator.hpp"

#include <algorithm>

namespace weakkey::core {

std::string CustomTextGenerator::normalize(const CustomTextRequest& request) {
  std::string text;
  text.reserve(std::min(request.text.size(), kMaxCustomChars));
  bool separator=false;
  for (char c : request.text) {
    if (c == ' ' || (c >= '\t' && c <= '\r')) {
      separator=false;
      if (text.empty() || (request.normalizeWhitespace && text.back()==' ')) continue;
      c=' ';
    } else if(c < ' ' || c > '~' || (!request.preservePunctuation && !isLowerLetter(c) &&
        !(c>='A'&&c<='Z') && !(c>='0'&&c<='9'))) {
      separator=!text.empty() && text.back()!=' ';
      continue;
    } else if (separator) {
      text+=' ';
      separator=false;
      if(text.size()==kMaxCustomChars)break;
    }
    if (c >= 'A' && c <= 'Z') {
      if (!request.preserveCase) c = static_cast<char>(c + ('a' - 'A'));
    }
    text += c;
    if (text.size() == kMaxCustomChars) break;
  }
  while (!text.empty() && text.back() == ' ') text.pop_back();
  return text;
}

std::string CustomTextGenerator::prepareForTrack(const CustomTextRequest& request,
                                                 std::string_view track,
                                                 bool codeAutoSkipIndent) {
  if (track == "code") {
    return prepareCodeText(request.text, codeAutoSkipIndent).targetKeys;
  }
  return normalize(request);
}

GeneratedSession CustomTextGenerator::generate(const GeneratorContext& ctx) const {
  GeneratedSession result;
  result.mode = mode();
  result.layout = ctx.settings.layout;
  result.text = normalize(request_);
  result.parts.assign(result.text.size(), 'c');
  return result;
}

} // namespace weakkey::core

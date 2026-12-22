#include "ui/text_decoding.hpp"

#include <QStringDecoder>

#if defined(Q_OS_MACOS)
#include <CoreFoundation/CoreFoundation.h>
#elif defined(Q_OS_WIN)
#include <qt_windows.h>
#endif

namespace weakkey::ui {
namespace {

// Qt's official desktop kits ship without ICU, so legacy Chinese text goes through the system codec.
std::optional<QString> decodeGb18030(const QByteArray& bytes) {
#if defined(Q_OS_MACOS)
  const CFStringRef text = CFStringCreateWithBytes(kCFAllocatorDefault, reinterpret_cast<const UInt8*>(bytes.constData()),
                                                   static_cast<CFIndex>(bytes.size()), kCFStringEncodingGB_18030_2000, false);
  if (!text) return std::nullopt;
  QString result = QString::fromCFString(text);
  CFRelease(text);
  return result;
#elif defined(Q_OS_WIN)
  constexpr UINT kCodePage = 54936;
  const int size = static_cast<int>(bytes.size());
  const int units = MultiByteToWideChar(kCodePage, MB_ERR_INVALID_CHARS, bytes.constData(), size, nullptr, 0);
  if (units <= 0) return std::nullopt;
  QString result(units, Qt::Uninitialized);
  MultiByteToWideChar(kCodePage, MB_ERR_INVALID_CHARS, bytes.constData(), size,
                      reinterpret_cast<wchar_t*>(result.data()), units);
  return result;
#else
  QStringDecoder decoder("GB18030");
  if (!decoder.isValid()) return std::nullopt;
  QString result = decoder.decode(bytes);
  if (decoder.hasError()) return std::nullopt;
  return result;
#endif
}

} // namespace

std::optional<QString> decodeTextFile(const QByteArray& bytes) {
  if (bytes.isEmpty()) return QString();
  const bool utf16 = bytes.startsWith("\xff\xfe") || bytes.startsWith("\xfe\xff");
  QStringDecoder decoder(utf16 ? QStringConverter::Utf16 : QStringConverter::Utf8, QStringConverter::Flag::Stateless);
  QString text = decoder.decode(bytes);
  if (!decoder.hasError()) return text;
  if (utf16) return std::nullopt;
  return decodeGb18030(bytes);
}

} // namespace weakkey::ui

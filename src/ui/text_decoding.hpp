#pragma once

#include <QByteArray>
#include <QString>
#include <optional>

namespace weakkey::ui {

// Word lists come from spreadsheets and older editors: UTF-8, UTF-16 with a byte order mark, or
// GB18030 (a superset of GBK). Returns nullopt instead of guessing when none of them fits.
std::optional<QString> decodeTextFile(const QByteArray& bytes);

} // namespace weakkey::ui

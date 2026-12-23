#pragma once

// Lightweight compile-time i18n for the Qt desktop edition (no .ts/.qm toolchain).
//
//  * Glossary terms shared with the Web edition (spec/i18n-glossary.json) are looked up by key:
//      T("nav.practice")            -> "Practice" / "练习"
//  * Everything else is an inline bilingual pair, resolved against the effective language:
//      L("Restart round", "重来本组")
//  * Count phrases with correct English plurals:
//      sessionsText(1) -> "1 session" / "1 组",  sessionsText(12) -> "12 sessions" / "12 组"
//
// Widgets connect to I18n::languageChanged and re-run their retranslateUi()/update(); nothing is
// rebuilt, so typing progress, timers and replay positions survive a language switch.

#include "core/canonical_v3.hpp"

#include <QObject>
#include <QString>

namespace weakkey::ui {

enum class Language { System, English, Chinese };

class I18n : public QObject {
  Q_OBJECT

 public:
  static I18n& instance();

  // Persisted user preference (QSettings "ui/language"). With persist=false the choice only
  // applies to this run (used by the --lang CLI flag).
  void setLanguage(Language language, bool persist = true);
  // Suppresses UI QSettings writes across views while Demo Mode is active.
  void setPersistEnabled(bool enabled) { persistEnabled_ = enabled; }
  bool isPersistEnabled() const { return persistEnabled_; }
  Language language() const { return language_; }
  // Never returns System: resolves System against the OS UI languages.
  Language effectiveLanguage() const { return effective_; }
  bool isChinese() const { return effective_ == Language::Chinese; }

  // Re-reads the stored preference; call once QCoreApplication names are set.
  void loadFromSettings();

  static Language systemLanguage();
  static QString languageToString(Language language);  // "system" | "en" | "zh-CN"
  static bool tryParseLanguage(const QString& raw, Language* out);

  // Platform UI font for the effective language (macOS EN: system SF; ZH: PingFang SC;
  // Windows EN: Segoe UI Variable / Segoe UI; ZH: Microsoft YaHei UI).
  static void applyPlatformFont();

 signals:
  void languageChanged(weakkey::ui::Language effective);

 private:
  explicit I18n(QObject* parent = nullptr);
  void resolve(bool notify);

  Language language_ = Language::System;
  Language effective_ = Language::English;
  bool sessionOverride_ = false;
  bool persistEnabled_ = true;
};

// Inline bilingual pair (UTF-8 literals).
QString L(const char* en, const char* zh);
// Glossary term (spec/i18n-glossary.json key). Unknown keys return the key itself.
QString T(const char* key);

// Count phrases.
QString sessionsText(long long n);              // "1 session" / "12 sessions" / "12 组"
QString timesText(long long n);                 // "1 time" / "3 times" / "3 次"
QString keysText(long long n);                  // "1 keystroke" / "N keystrokes" / "N 次击键"
QString wordsText(long long n);                 // "1 word" / "40 words" / "40 词"
QString groupsText(long long n);                // "1 group" / "N groups" / "N 串"
QString charsText(long long n);                 // "1 character" / "N characters" / "N 字"
// Locale-aware thousands separator ("10,000").
QString groupedNumber(long long n);

// v3.0 canonical enum labels (backed by spec/i18n-glossary.json).
QString trackLabel(v3::Track track);
QString trackShortLabel(v3::Track track);
QString schemeLabel(v3::SchemeId scheme);
QString freqModeLabel(v3::FreqMode mode);
QString lexiconKindLabel(v3::LexiconKind kind);
QString rubyLayoutLabel(v3::RubyLayout layout);
QString hintModeLabel(v3::HintMode mode);

} // namespace weakkey::ui

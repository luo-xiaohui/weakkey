#include "ui/i18n.hpp"

#include <QApplication>
#include <QFont>
#include <QFontDatabase>
#include <QLocale>
#include <QSettings>
#include <QStringList>

#include <cstring>
#include <optional>
#include <string_view>

namespace weakkey::ui {

namespace {

const char* const kLanguageKey = "ui/language";

struct Term {
  std::string_view key;
  const char* en;
  const char* zh;
};

// Mirrors spec/i18n-glossary.json (version 3). Keep both in sync.
constexpr Term kGlossary[] = {
    {"nav.practice", "Practice", "练习"},
    {"nav.stats", "Stats", "统计"},
    {"nav.data", "Data", "数据"},
    {"nav.display", "Display", "显示"},
    {"mode.letter", "Letters", "字母练习"},
    {"mode.bigram", "Bigrams", "组合练习"},
    {"mode.test", "60s Test", "标准测试 (60s)"},
    {"mode.custom", "Custom Text", "自定义文本"},
    {"mode.drill", "Drill misses", "错词短训"},
    {"track.en", "English", "英文"},
    {"track.zh-quanpin", "Chinese Quanpin", "中文全拼"},
    {"track.zh-shuangpin", "Chinese Shuangpin", "中文双拼"},
    {"scheme.none", "None", "无"},
    {"scheme.quanpin", "Quanpin", "全拼"},
    {"scheme.xiaohe", "Xiaohe", "小鹤双拼"},
    {"scheme.ziranma", "Ziranma", "自然码"},
    {"scheme.microsoft", "Microsoft", "微软双拼"},
    {"scheme.sogou", "Sogou", "搜狗双拼"},
    {"scheme.abc", "Smart ABC", "智能 ABC"},
    {"ruby.pinyin_top", "Pinyin Above", "拼音在上"},
    {"ruby.hanzi_top", "Hanzi Above", "汉字在上"},
    {"hint.always", "Always Show", "常显提示"},
    {"hint.smart_fade", "Smart Fade", "智能渐隐"},
    {"hint.error_only", "Error Only", "仅错显提示"},
    {"lexicon.kind.list", "Word List", "词表"},
    {"lexicon.kind.corpus", "Corpus", "语料文章"},
    {"lexicon.freq.general", "General Frequency", "通用词频"},
    {"lexicon.freq.auto", "Auto Blend", "智能混合"},
    {"lexicon.freq.bank_only", "Deck Only", "仅词库内频度"},
    {"source.builtin", "Built-in", "内置词库"},
    {"source.installed", "Installed", "已安装词库"},
    {"source.sandbox", "Sandbox", "沙盒隔离"},
    {"source.temporary", "Temporary", "临时文本"},
    {"source.legacy", "Legacy", "历史迁移"},
    {"sandbox.badge", "Sandbox Mode", "沙盒模式"},
    {"sandbox.banner", "Sandbox session (isolated from long-term mastery)", "沙盒练习（与长期弱点模型隔离）"},
    {"sandbox.exit", "Exit Sandbox", "退出沙盒"},
    {"stats.tab.overview", "Overview", "总览"},
    {"stats.tab.trend", "Trend", "速度趋势"},
    {"stats.tab.weakness", "Weakness", "弱点诊断"},
    {"stats.tab.letters", "Letters", "字母分析"},
    {"stats.tab.bigrams", "Bigrams", "组合分析"},
    {"stats.tab.errors", "Errors", "错误类型"},
    {"stats.tab.records", "Records", "练习记录"},
    {"stats.subtab.letters", "Letters", "单字母"},
    {"stats.subtab.bigrams", "Bigrams", "双字母组合"},
    {"stats.subtab.keys", "Keys", "键位热区"},
    {"stats.subtab.initials_finals", "Initials & Finals", "声母 / 韵母"},
    {"stats.subtab.syllables", "Syllables", "音节诊断"},
    {"stats.subtab.key_slots", "Key Slots", "双拼键槽"},
    {"stats.subtab.sp_pairs", "Shuangpin Pairs", "双拼键对"},
    {"stats.subtab.cross_char", "Cross-Char", "跨字衔接"},
    {"filter.all", "All Time", "全部"},
    {"filter.today", "Today", "今天"},
    {"filter.last_7_days", "Last 7 Days", "近 7 天"},
    {"filter.last_30_days", "Last 30 Days", "近 30 天"},
    {"filter.last_10_sessions", "Last 10", "近 10 组"},
    {"filter.last_30_sessions", "Last 30", "近 30 组"},
    {"theme.auto", "System", "跟随系统"},
    {"theme.light", "Light", "浅色"},
    {"theme.dark", "Dark", "深色"},
    {"lang.system", "System", "跟随系统"},
    {"lang.en", "English", "English"},
    {"lang.zh", "简体中文", "简体中文"},
    {"kb.show", "Show", "显示"},
    {"kb.dim", "Dim", "调淡"},
    {"kb.hide", "Hide", "隐藏"},
    {"layout.qwerty", "QWERTY", "QWERTY"},
    {"layout.colemak", "Colemak", "Colemak"},
    {"layout.colemak_dh", "Colemak-DH", "Colemak-DH"},
    {"layout.dvorak", "Dvorak", "Dvorak"},
    {"metric.impact", "Impact Score", "弱点影响分"},
    {"metric.excess_lat", "Excess Latency", "耗时超出"},
    {"metric.saved_per_1k", "s / 1k words", "秒 / 千词"},
    {"metric.saved_per_1k_zh", "s / 1k chars", "秒 / 千字"},
    {"sandbox.view", "Sandbox View", "沙盒视图"},
    {"stats.limited_coverage", "Limited deck sample", "词库样本受限"},
    {"metric.probe", "Probe Only", "探针"},
    {"metric.full_session", "Full Session", "整组"},
    {"metric.pacer", "Pacer", "领跑"},
    {"metric.hesitations", "Hesitations", "词内卡顿"},
    {"metric.rhythm_iqr", "Rhythm IQR", "节奏波动"},
    {"metric.word_initial", "Word-Initial", "词首停顿"},
    {"focus.active", "Active", "正在练"},
    {"focus.pending_verify", "Verifying", "待验证"},
    {"focus.done", "Graduated", "已达标"},
    {"focus.review_due", "Review Due", "待复查"},
    {"focus.relapsed", "Relapsed", "回退复训"},
    {"focus.rest", "Resting", "暂休中"},
    {"focus.past", "Past", "以前练过"},
    {"focus.manual", "Pinned Focus", "手动专练"},
    {"focus.back_to_auto", "Back to Auto", "改回自动"},
    {"zh.diag.initial", "Initial", "声母"},
    {"zh.diag.final", "Final", "韵母"},
    {"zh.diag.zero_initial", "Zero Initial", "零声母"},
    {"zh.diag.zero_lead", "Zero-Initial Lead", "零声母引导键"},
    {"zh.diag.zero_final", "Zero-Initial Final", "零声母韵母键"},
    {"zh.diag.syllable", "Syllable", "音节"},
    {"zh.diag.key_slot", "Key Slot", "键位槽"},
    {"zh.diag.sp_pair", "Shuangpin Pair", "双拼键对"},
    {"zh.diag.cross_char", "Cross-Char Transition", "跨字衔接"},
    {"zh.diag.semicolon_key", "Semicolon Key (;)", "分号键 (;)"},
    {"err.ahead", "Anticipation (Ahead)", "抢打下一键"},
    {"err.repeat", "Double-Tap (Repeat)", "重复上一键"},
    {"err.samefinger", "Same-Finger Slip", "同指错排"},
    {"err.adjacent", "Adjacent Key", "邻键误触"},
    {"err.samehand", "Same-Hand Finger Mix", "同手错指"},
    {"err.crosshand", "Cross-Hand Mix", "左右手混淆"},
    {"err.other", "Other", "其他错误"},
    {"cat.same", "Same Key", "同键连击"},
    {"cat.finger", "Same Finger (SFB)", "同指跨键"},
    {"cat.hand", "Same Hand", "同手不同指"},
    {"cat.alt", "Alternating Hands", "左右交替"},
    {"replay.fast", "Fast Sweep", "匀速快览"},
    {"replay.realtime", "Real Rhythm", "真实节奏"},
    {"demo.try_sample", "Explore with sample data", "载入演示数据体验"},
    {"demo.banner", "Demo data (in-memory only)", "演示数据模式（仅内存，不写入本地）"},
    {"demo.exit", "Exit Demo", "退出演示"},
};

QString plural(long long n, const char* one, const char* many, const char* zh) {
  if (I18n::instance().isChinese()) {
    return QStringLiteral("%1 %2").arg(groupedNumber(n), QString::fromUtf8(zh));
  }
  return QStringLiteral("%1 %2").arg(groupedNumber(n), QString::fromUtf8(n == 1 ? one : many));
}

} // namespace

I18n& I18n::instance() {
  static I18n inst;
  return inst;
}

I18n::I18n(QObject* parent) : QObject(parent) {
  resolve(false);
}

Language I18n::systemLanguage() {
  const QStringList langs = QLocale::system().uiLanguages();
  const QString first = langs.isEmpty() ? QLocale::system().name() : langs.front();
  return first.startsWith(QStringLiteral("zh"), Qt::CaseInsensitive) ? Language::Chinese : Language::English;
}

QString I18n::languageToString(Language language) {
  switch (language) {
    case Language::English: return QStringLiteral("en");
    case Language::Chinese: return QStringLiteral("zh-CN");
    case Language::System: break;
  }
  return QStringLiteral("system");
}

bool I18n::tryParseLanguage(const QString& raw, Language* out) {
  const QString low = raw.trimmed().toLower();
  std::optional<Language> parsed;
  if (low == QStringLiteral("en") || low == QStringLiteral("en-us") || low == QStringLiteral("english")) {
    parsed = Language::English;
  } else if (low == QStringLiteral("zh") || low == QStringLiteral("zh-cn") || low == QStringLiteral("zh-hans") ||
             low == QStringLiteral("chinese")) {
    parsed = Language::Chinese;
  } else if (low == QStringLiteral("system") || low == QStringLiteral("auto")) {
    parsed = Language::System;
  }
  if (!parsed) return false;
  if (out) *out = *parsed;
  return true;
}

void I18n::loadFromSettings() {
  if (sessionOverride_) return;
  Language stored = Language::System;
  tryParseLanguage(QSettings().value(QString::fromLatin1(kLanguageKey), QStringLiteral("system")).toString(), &stored);
  language_ = stored;
  resolve(true);
}

void I18n::setLanguage(Language language, bool persist) {
  if (persist && persistEnabled_) {
    QSettings().setValue(QString::fromLatin1(kLanguageKey), languageToString(language));
    sessionOverride_ = false;
  } else if (!persist) {
    sessionOverride_ = true;
  }
  language_ = language;
  resolve(true);
}

void I18n::resolve(bool notify) {
  const Language next = language_ == Language::System ? systemLanguage() : language_;
  const bool changed = next != effective_;
  effective_ = next;
  if (changed && notify) {
    if (qobject_cast<QApplication*>(QCoreApplication::instance())) applyPlatformFont();
    emit languageChanged(effective_);
  }
}

void I18n::applyPlatformFont() {
  auto* app = qobject_cast<QApplication*>(QCoreApplication::instance());
  if (!app) return;
  static const QFont systemDefault = QApplication::font();
  QFont font = systemDefault;
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
  const bool zh = I18n::instance().isChinese();
#ifdef Q_OS_WIN
  const QStringList preferred = zh ? QStringList{QStringLiteral("Microsoft YaHei UI")}
                                   : QStringList{QStringLiteral("Segoe UI Variable Text"),
                                                 QStringLiteral("Segoe UI Variable"), QStringLiteral("Segoe UI")};
#else
  // English keeps the native SF Pro system font (CJK glyphs fall back automatically).
  const QStringList preferred = zh ? QStringList{QStringLiteral("PingFang SC")} : QStringList{};
#endif
  const auto available = QFontDatabase::families();
  for (const auto& family : preferred) {
    if (available.contains(family)) {
      font.setFamily(family);
      break;
    }
  }
#endif
  if (QApplication::font() != font) QApplication::setFont(font);
}

QString L(const char* en, const char* zh) {
  return QString::fromUtf8(I18n::instance().isChinese() ? zh : en);
}

QString T(const char* key) {
  const std::string_view k(key);
  for (const auto& term : kGlossary) {
    if (term.key == k) return QString::fromUtf8(I18n::instance().isChinese() ? term.zh : term.en);
  }
  return QString::fromUtf8(key);
}

QString groupedNumber(long long n) {
  return QLocale(QLocale::English).toString(n);
}

QString sessionsText(long long n) { return plural(n, "session", "sessions", "组"); }
QString timesText(long long n) { return plural(n, "time", "times", "次"); }
QString keysText(long long n) { return plural(n, "keystroke", "keystrokes", "次击键"); }
QString wordsText(long long n) { return plural(n, "word", "words", "词"); }
QString groupsText(long long n) { return plural(n, "group", "groups", "串"); }
QString charsText(long long n) { return plural(n, "character", "characters", "字"); }

QString trackLabel(v3::Track track) {
  switch (track) {
    case v3::Track::Code: return L("Code","编程");
    case v3::Track::Keys: return L("Letter groups","字母组");
    case v3::Track::En: return T("track.en");
    case v3::Track::ZhQuanpin: return T("track.zh-quanpin");
    case v3::Track::ZhShuangpin: return T("track.zh-shuangpin");
  }
  return T("track.en");
}

QString trackShortLabel(v3::Track track) {
  switch (track) {
    case v3::Track::Code: return L("Code","编程");
    case v3::Track::Keys: return L("Keys","字母组");
    case v3::Track::En: return L("EN", "英文");
    case v3::Track::ZhQuanpin: return L("QP", "全拼");
    case v3::Track::ZhShuangpin: return L("SP", "双拼");
  }
  return L("EN", "英文");
}

QString schemeLabel(v3::SchemeId scheme) {
  switch (scheme) {
    case v3::SchemeId::None: return T("scheme.none");
    case v3::SchemeId::Quanpin: return T("scheme.quanpin");
    case v3::SchemeId::KeysRandom: return L("Random","随机");
    case v3::SchemeId::KeysSmooth: return L("Natural","自然");
    case v3::SchemeId::CodeSymbols: return L("Symbols","符号");
    case v3::SchemeId::CodeCpp: return QStringLiteral("C++");
    case v3::SchemeId::CodePython: return QStringLiteral("Python");
    case v3::SchemeId::CodeJsts: return QStringLiteral("JS/TS");
    case v3::SchemeId::CodeJava: return QStringLiteral("Java");
    case v3::SchemeId::Xiaohe: return T("scheme.xiaohe");
    case v3::SchemeId::Ziranma: return T("scheme.ziranma");
    case v3::SchemeId::Microsoft: return T("scheme.microsoft");
    case v3::SchemeId::Sogou: return T("scheme.sogou");
    case v3::SchemeId::Abc: return T("scheme.abc");
  }
  return T("scheme.none");
}

QString freqModeLabel(v3::FreqMode mode) {
  switch (mode) {
    case v3::FreqMode::General: return T("lexicon.freq.general");
    case v3::FreqMode::Auto: return T("lexicon.freq.auto");
    case v3::FreqMode::BankOnly: return T("lexicon.freq.bank_only");
  }
  return T("lexicon.freq.general");
}

QString lexiconKindLabel(v3::LexiconKind kind) {
  switch (kind) {
    case v3::LexiconKind::List: return T("lexicon.kind.list");
    case v3::LexiconKind::Corpus: return T("lexicon.kind.corpus");
  }
  return T("lexicon.kind.list");
}

QString rubyLayoutLabel(v3::RubyLayout layout) {
  switch (layout) {
    case v3::RubyLayout::PinyinTop: return T("ruby.pinyin_top");
    case v3::RubyLayout::HanziTop: return T("ruby.hanzi_top");
  }
  return T("ruby.pinyin_top");
}

QString hintModeLabel(v3::HintMode mode) {
  switch (mode) {
    case v3::HintMode::Always: return T("hint.always");
    case v3::HintMode::SmartFade: return T("hint.smart_fade");
    case v3::HintMode::ErrorOnly: return T("hint.error_only");
  }
  return T("hint.always");
}

} // namespace weakkey::ui

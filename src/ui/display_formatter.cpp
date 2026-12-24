#include "ui/display_formatter.hpp"
#include "ui/theme_manager.hpp"

#include "core/keyboard_layout.hpp"
#include "core/pinyin_tables.hpp"
#include "ui/i18n.hpp"

#include <cmath>
#include <cstdlib>

namespace weakkey::ui::fmt {

QString mode(core::Mode m) {
  switch (m) {
    case core::Mode::Letter: return T("mode.letter");
    case core::Mode::Bigram: return T("mode.bigram");
    case core::Mode::Test: return T("mode.test");
    case core::Mode::Custom: return T("mode.custom");
    case core::Mode::Affix: return L("Affixes & roots", "词缀词根");
  }
  return {};
}

QString modeForTrack(core::Mode m, v3::Track track) {
  if (track == v3::Track::Keys && m == core::Mode::Letter) return L("Single keys", "单键练习");
  if (track == v3::Track::Code) {
    switch (m) {
      case core::Mode::Letter: return L("Symbols", "符号练习");
      case core::Mode::Bigram: return L("Symbol combos", "符号组合");
      case core::Mode::Test: return T("mode.test");
      case core::Mode::Custom: return L("Paste code", "粘贴代码");
      case core::Mode::Affix: break;
    }
  }
  if (v3::capabilities(track).isChinese) {
    const bool shuangpin = track == v3::Track::ZhShuangpin;
    switch (m) {
      case core::Mode::Letter:
        return shuangpin ? L("Scheme keys", "方案键位") : L("Keys / initials & finals", "键位 / 声韵");
      case core::Mode::Bigram:
        return shuangpin ? L("In-character / cross", "字内 / 跨字") : L("Syllables", "音节练习");
      case core::Mode::Test: return T("mode.test");
      case core::Mode::Custom: return T("mode.custom");
      case core::Mode::Affix: break;
    }
  }
  return mode(m);
}

QString finger(core::Finger f) {
  switch (f) {
    case core::Finger::LeftPinky: return L("Left pinky", "左手小指");
    case core::Finger::LeftRing: return L("Left ring", "左手无名指");
    case core::Finger::LeftMiddle: return L("Left middle", "左手中指");
    case core::Finger::LeftIndex: return L("Left index", "左手食指");
    case core::Finger::RightIndex: return L("Right index", "右手食指");
    case core::Finger::RightMiddle: return L("Right middle", "右手中指");
    case core::Finger::RightRing: return L("Right ring", "右手无名指");
    case core::Finger::RightPinky: return L("Right pinky", "右手小指");
  }
  return {};
}

QString hand(core::Hand h) {
  return h == core::Hand::Left ? L("Left hand", "左手") : L("Right hand", "右手");
}

QString fingerForKey(char32_t key, core::KeyboardLayoutId layoutId) {
  if (key == U' ') return L("Thumb", "拇指");
  if (const auto f = core::KeyboardLayout::finger(key, layoutId)) return finger(*f);
  return {};
}

QString relation(core::KeyRelation r) {
  switch (r) {
    case core::KeyRelation::Unknown: return {};
    case core::KeyRelation::Space: return L("Space timing", "空格节奏");
    case core::KeyRelation::SameKey: return L("Same key", "同一键");
    case core::KeyRelation::SameFinger: return L("Same finger", "同一手指");
    case core::KeyRelation::Adjacent: return L("Adjacent key", "相邻键");
    case core::KeyRelation::SameHand: return L("Same hand", "同一只手");
    case core::KeyRelation::CrossHand: return L("Cross-hand", "左右手混淆");
  }
  return {};
}

QString relationForPair(char32_t target, char32_t typed, core::KeyboardLayoutId layoutId,
                        const std::optional<core::ConfusionMeta>& meta) {
  core::KeyRelation rel = core::KeyboardLayout::relation(target, typed, layoutId);
  if (meta && !meta->relations.empty()) {
    int bestCount = -1;
    for (const auto& [r, cnt] : meta->relations) {
      if (cnt > bestCount) {
        bestCount = cnt;
        rel = r;
      }
    }
  }
  QString text = relation(rel);
  if (meta && meta->n > 0 && static_cast<double>(meta->ahead) / meta->n >= 0.5) {
    const QString ahead = L("mostly typed early", "多为抢打");
    text = text.isEmpty() ? ahead : text + QStringLiteral(" · ") + ahead;
  }
  return text;
}

QString errorKind(core::ErrorKind k) {
  switch (k) {
    case core::ErrorKind::Ahead: return T("err.ahead");
    case core::ErrorKind::Repeat: return T("err.repeat");
    case core::ErrorKind::SameFinger: return T("err.samefinger");
    case core::ErrorKind::Adjacent: return T("err.adjacent");
    case core::ErrorKind::SameHand: return T("err.samehand");
    case core::ErrorKind::CrossHand: return T("err.crosshand");
    case core::ErrorKind::Other: return T("err.other");
  }
  return {};
}

QString errorKindTip(core::ErrorKind k) {
  switch (k) {
    case core::ErrorKind::Ahead:
      return L("The next letter landed first. Slow down and keep an even rhythm, one key at a time.",
               "手指顺序没对齐：后一个字母先落下了。放慢、按节奏一个一个打。");
    case core::ErrorKind::Repeat:
      return L("The previous key was pressed again, common when repeating the same rhythm.",
               "上一个键又按了一次，常见于连打相同节奏时。");
    case core::ErrorKind::SameFinger:
      return L("The same finger hit the wrong row (e.g. o vs l). Practice that finger's reach.",
               "同一根手指负责的上下排键按错，比如 o 和 l。练这根手指的伸缩。");
    case core::ErrorKind::Adjacent:
      return L("A neighbouring key was hit; aim for the key centre.", "按到了旁边的键，键位不够准。");
    case core::ErrorKind::SameHand:
      return L("Right hand, wrong finger.", "同一只手但用错了手指。");
    case core::ErrorKind::CrossHand:
      return L("The other hand fired first, common in alternating-hand pairs.",
               "另一只手的键先按了，常见于两手交替的组合。");
    case core::ErrorKind::Other:
      return L("Doesn't fit the categories above.", "不属于以上几类。");
  }
  return {};
}

QString category(core::BigramCategory c) {
  switch (c) {
    case core::BigramCategory::SameKey: return T("cat.same");
    case core::BigramCategory::SameFinger: return T("cat.finger");
    case core::BigramCategory::SameHand: return T("cat.hand");
    case core::BigramCategory::Alternate: return T("cat.alt");
  }
  return {};
}

QString layout(core::KeyboardLayoutId id) {
  switch (id) {
    case core::KeyboardLayoutId::QwertyUs: return T("layout.qwerty");
    case core::KeyboardLayoutId::Colemak: return T("layout.colemak");
    case core::KeyboardLayoutId::ColemakDh: return T("layout.colemak_dh");
    case core::KeyboardLayoutId::Dvorak: return T("layout.dvorak");
  }
  return {};
}

QString statsRange(core::StatsRange r) {
  switch (r) {
    case core::StatsRange::All: return T("filter.all");
    case core::StatsRange::Today: return T("filter.today");
    case core::StatsRange::Last7Days: return T("filter.last_7_days");
    case core::StatsRange::Last30Days: return T("filter.last_30_days");
    case core::StatsRange::Last10Sessions: return T("filter.last_10_sessions");
    case core::StatsRange::Last30Sessions: return T("filter.last_30_sessions");
  }
  return {};
}

QString paceText(double wpm, const core::SessionRecord& record) {
  if (!v3::capabilities(record.track).isChinese) return QStringLiteral("%1 WPM").arg(std::round(wpm), 0, 'f', 0);
  if (record.units.empty() || record.text.empty()) return {};
  return L("about %1 CPM", "约 %1 字/分")
      .arg(std::round(wpm * 5 * static_cast<double>(record.units.size()) / static_cast<double>(record.text.size())), 0, 'f', 0);
}

QString focusState(core::FocusState s) {
  switch (s) {
    case core::FocusState::Active: return T("focus.active");
    case core::FocusState::Done: return T("focus.done");
    case core::FocusState::Rest: return T("focus.rest");
    case core::FocusState::Past: return T("focus.past");
    case core::FocusState::Verify: return T("focus.pending_verify");
    case core::FocusState::Review: return T("focus.review_due");
  }
  return {};
}

core::FocusState focusStateOf(const core::FocusCapsuleVM& capsule) {
  if (capsule.flags.stale) return core::FocusState::Past;
  if (capsule.flags.resting) return core::FocusState::Rest;
  switch (capsule.phase) {
    case core::Phase::Active:
    case core::Phase::Relapsed: return core::FocusState::Active;
    case core::Phase::PendingVerify: return core::FocusState::Verify;
    case core::Phase::ReviewDue: return core::FocusState::Review;
    case core::Phase::Done: return core::FocusState::Done;
  }
  return core::FocusState::Past;
}

QString focusStateFull(core::FocusState s, std::size_t checks) {
  return s == core::FocusState::Verify ? QStringLiteral("%1 %2/6").arg(focusState(s)).arg(checks) : focusState(s);
}

QString weakUnit(v3::Track track, core::Mode m) {
  const bool pair = m == core::Mode::Bigram;
  if (track == v3::Track::Code && !pair) return L("weak symbol", "弱符号");
  if (track == v3::Track::ZhQuanpin && pair) return L("weak syllable", "弱音节");
  if (pair) return L("weak pair", "弱组合");
  return track == v3::Track::En ? L("weak letter", "弱字母") : L("weak key", "弱键");
}

QString focusStateTip(core::FocusState s, std::size_t checks) {
  switch (s) {
    case core::FocusState::Active: return L("A focus of the current rounds", "正在重点练习");
    case core::FocusState::Rest: return L("Off for a few rounds after several in a row", "连练几组后先歇一歇，再接着练");
    case core::FocusState::Verify:
      return L("On target lately. Other words show whether it holds, %1/6 checks done", "最近已达标，换一批内容检验是否练稳，已检验 %1/6 次").arg(checks);
    case core::FocusState::Review: return L("Due for a review in the coming rounds", "到了复习时间，会安排抽查");
    case core::FocusState::Done: return L("Reached its goal", "已达到训练目标");
    case core::FocusState::Past: return L("Was a focus before, not now", "以前专练过，目前不是重点");
  }
  return {};
}

QColor focusStateColor(core::FocusState s, const ThemePalette& pal) {
  switch (s) {
    case core::FocusState::Active: return pal.accent;
    case core::FocusState::Done: return pal.ok;
    case core::FocusState::Rest:
    case core::FocusState::Verify:
    case core::FocusState::Review: return pal.text2;
    case core::FocusState::Past: return pal.textMuted;
  }
  return pal.textMuted;
}

QString focusExplanation(const core::FocusExplanation& why) {
  QStringList parts;
  if (why.bottleneck) parts << L("Bottleneck focus", "卡壳攻坚");
  if (why.manual) parts << T("focus.manual");
  if (why.latencyDeltaMs && std::abs(*why.latencyDeltaMs) >= 1.0) {
    const double d = *why.latencyDeltaMs;
    parts << (d >= 0 ? L("%1 ms slower than similar keys", "比同类慢 %1 ms")
                     : L("%1 ms faster than similar keys", "比同类快 %1 ms"))
                 .arg(std::lround(std::abs(d)));
  }
  if (why.errorCostMs >= 1.0) {
    parts << L("errors cost +%1 ms", "出错折合 +%1 ms").arg(std::lround(why.errorCostMs));
  }
  if (why.secondsPerThousandWords) {
    parts << secondsPerThousand(*why.secondsPerThousandWords);
  }
  if (why.consecutiveSessions > 1) {
    parts << L("in focus for %1 rounds", "已连续练 %1 组").arg(why.consecutiveSessions);
  }
  return parts.join(QStringLiteral(" · "));
}

QString errorExample(const core::ErrorExample& ex) {
  const QString word = QString::fromStdString(ex.word);
  const QString pair = QStringLiteral("%1 → %2").arg(visibleChar(static_cast<unsigned char>(ex.target)),
                                                      visibleChar(ex.typed));
  return word.isEmpty() ? pair : QStringLiteral("%1 (%2)").arg(word, pair);
}

QString backupError(storage::BackupErrorCode code, const QString& param) {
  using C = storage::BackupErrorCode;
  switch (code) {
    case C::None: return {};
    case C::FileReadFailure: return L("Couldn't read the file.", "无法读取文件。");
    case C::InvalidJson:
      return param.isEmpty() ? L("The file isn't valid JSON.", "文件不是有效的 JSON。")
                             : L("The file isn't valid JSON (%1).", "文件不是有效的 JSON（%1）。").arg(param);
    case C::InvalidEnvelope:
      return L("Not a WeakKey backup: field “%1” is missing or invalid.", "不是 WeakKey 备份：字段「%1」缺失或格式不对。")
          .arg(param);
    case C::UnsupportedApp:
      return L("This backup was made by another app (%1).", "这是其他应用生成的备份（%1）。").arg(param);
    case C::UnsupportedVersion:
      return L("Backup version %1 isn't supported by this release.", "当前版本不支持备份格式版本 %1。").arg(param);
    case C::SummaryFile:
      return L("This is an analysis summary, not a full backup. Choose a full backup JSON.",
               "这是分析摘要文件，不是完整备份。请选择完整备份 JSON。");
    case C::InvalidPreferences: return L("The backup's preferences block is invalid.", "备份中的偏好设置格式不对。");
    case C::NoValidSessions: return L("No valid practice sessions in this file.", "文件中没有有效的练习记录。");
    case C::FileTooLarge:
      return L("The file is too large (limit %1 bytes).", "文件过大（上限 %1 字节）。").arg(param);
    case C::TooManySessions: return L("Too many sessions (limit %1).", "练习组数过多（上限 %1）。").arg(param);
    case C::TooManyEvents: return L("Too many keystrokes (limit %1).", "击键数过多（上限 %1）。").arg(param);
    case C::StorageFailure:
      return L("Couldn't write to the local database: %1", "写入本地数据库失败：%1").arg(param);
  }
  return {};
}

QString visibleChar(char32_t c) {
  if (c == U' ') return L("Space", "空格");
  if (c == U'\n') return L("Enter", "回车");
  if (c == U'\b') return QStringLiteral("⌫");
  if (c == 0) return {};
  if (!core::isUnicodeScalar(c)) return QStringLiteral("?");
  return QString::fromStdString(core::utf8FromCodepoint(c));
}

QString savedSeconds(double seconds) {
  return seconds > 0 && seconds < 0.1 ? QStringLiteral("<0.1") : QString::number(seconds, 'f', 1);
}

QString secondsPerThousand(double seconds, bool isChineseTrack) {
  return QStringLiteral("%1 %2")
      .arg(savedSeconds(seconds))
      .arg(T(isChineseTrack ? "metric.saved_per_1k_zh" : "metric.saved_per_1k"));
}

// In letter groups every key counts the same, so the extra time of one press says it all.
double savedValue(double savedSecPerK,v3::Track track) {return track==v3::Track::Keys?savedSecPerK*26/4.5:savedSecPerK;}
QString secondsPerThousand(double seconds,v3::Track track) {
  if(track==v3::Track::Keys) return QStringLiteral("%1 ms").arg(savedValue(seconds,track),0,'f',0);
  if(track==v3::Track::Code) return savedSeconds(seconds)+L(" s / 1k chars"," 秒 / 千字符");
  return secondsPerThousand(seconds,v3::capabilities(track).isChinese);
}

// Keep arbitrary ASCII symbols out of URL delimiters and HTML attributes.
QString detailHref(bool letter,const QString& key) {
  return (letter?QStringLiteral("detail:l/"):QStringLiteral("detail:b/"))+
      QString::fromLatin1(key.toUtf8().toHex());
}
std::optional<std::pair<bool,QString>> parseDetailPath(const QString& path) {
  for(const auto& prefix:{QStringLiteral("letter:"),QStringLiteral("bigram:")})
    if(path.startsWith(prefix) && path.size()>prefix.size())
      return std::pair{prefix==QStringLiteral("letter:"),path.mid(prefix.size())};
  if(!path.startsWith(QStringLiteral("l/")) && !path.startsWith(QStringLiteral("b/")))return {};
  const auto hex=path.mid(2).toLatin1();
  const auto bytes=QByteArray::fromHex(hex);
  if(bytes.isEmpty() || bytes.toHex()!=hex) return {};
  return std::pair{path[0]==QLatin1Char('l'),QString::fromUtf8(bytes)};
}

QString v3UnitLabel(const std::string& unitKey,v3::Track track) {
  if(unitKey.starts_with("prefix:")) return QString::fromStdString(unitKey.substr(7))+QLatin1Char('-');
  if(unitKey.starts_with("suffix:")) return QLatin1Char('-')+QString::fromStdString(unitKey.substr(7));
  if(unitKey.starts_with("root:")) return QString::fromStdString(unitKey.substr(5));
  if(v3::capabilities(track).isChinese && unitKey.size()==1)
    return L("Key %1","按键 %1").arg(QString::fromStdString(unitKey));
  if (unitKey.rfind("dim:", 0) == 0) {
    const int idx = std::atoi(unitKey.c_str() + 4);
    if (idx >= 0 && static_cast<std::size_t>(idx) < v3::kInitialCount) {
      return QStringLiteral("%1 %2")
          .arg(T("zh.diag.initial"),
               QString::fromLatin1(v3::kInitials23[static_cast<std::size_t>(idx)].data(),
                                   static_cast<qsizetype>(v3::kInitials23[static_cast<std::size_t>(idx)].size())));
    }
    if (idx == static_cast<int>(v3::kZeroInitialId)) {
      return T("zh.diag.zero_initial");
    }
    const int fIdx = idx - static_cast<int>(v3::kInitialCount) - 1;
    if (fIdx >= 0 && static_cast<std::size_t>(fIdx) < v3::kFinalCount) {
      return QStringLiteral("%1 %2")
          .arg(T("zh.diag.final"),
               QString::fromLatin1(v3::kFinals34[static_cast<std::size_t>(fIdx)].data(),
                                   static_cast<qsizetype>(v3::kFinals34[static_cast<std::size_t>(fIdx)].size())));
    }
  }
  if (unitKey.rfind("syl:", 0) == 0) {
    return QString::fromStdString(unitKey.substr(4));
  }
  if (unitKey.rfind("sym:", 0) == 0) {
    return QString::fromStdString(unitKey.substr(4));
  }
  if (unitKey.rfind("cpair:", 0) == 0) {
    return QString::fromStdString(unitKey.substr(6));
  }
  if (unitKey.rfind("shift:", 0) == 0) {
    const std::string side = unitKey.substr(6);
    if (side == "L") return L("L-Shift", "左 Shift");
    if (side == "R") return L("R-Shift", "右 Shift");
    if (side == "same_hand") return L("Same-hand Shift", "同手 Shift");
    return QString::fromStdString(side);
  }
  if (unitKey.rfind("final:", 0) == 0) {
    const std::string rest = unitKey.substr(6);
    const std::size_t sep = rest.find(':');
    if (sep != std::string::npos) {
      return QStringLiteral("%1 %2 (%3)")
          .arg(T("zh.diag.final"), QString::fromStdString(rest.substr(sep + 1)),
               QString::fromStdString(rest.substr(0, sep)).toUpper());
    }
    return QString::fromStdString(rest);
  }
  if (unitKey.rfind("in_syllable:", 0) == 0) {
    const std::string pair = unitKey.substr(12);
    if (pair.size() == 2) {
      return QStringLiteral("%1→%2").arg(QChar::fromLatin1(pair[0]), QChar::fromLatin1(pair[1]));
    }
    return QString::fromStdString(pair);
  }
  if (unitKey.rfind("cross_syllable:", 0) == 0) {
    const std::string pair = unitKey.substr(15);
    if (pair.size() == 2) {
      return QStringLiteral("%1 → %2").arg(QChar::fromLatin1(pair[0]), QChar::fromLatin1(pair[1]));
    }
    return QString::fromStdString(pair);
  }
  return QString::fromStdString(unitKey);
}

QString v3ShortLabel(const std::string& unitKey, v3::Track track) {
  if (unitKey.empty()) return {};
  if (unitKey.size() == 1) return QString::fromStdString(unitKey);
  if (unitKey.rfind("dim:", 0) == 0) {
    const int idx = std::atoi(unitKey.c_str() + 4);
    if (idx >= 0 && static_cast<std::size_t>(idx) < v3::kInitialCount) {
      return QString::fromLatin1(v3::kInitials23[static_cast<std::size_t>(idx)].data(),
                                 static_cast<qsizetype>(v3::kInitials23[static_cast<std::size_t>(idx)].size()));
    }
    if (idx == static_cast<int>(v3::kZeroInitialId)) {
      return QStringLiteral("∅");
    }
    const int fIdx = idx - static_cast<int>(v3::kInitialCount) - 1;
    if (fIdx >= 0 && static_cast<std::size_t>(fIdx) < v3::kFinalCount) {
      return QString::fromLatin1(v3::kFinals34[static_cast<std::size_t>(fIdx)].data(),
                                 static_cast<qsizetype>(v3::kFinals34[static_cast<std::size_t>(fIdx)].size()));
    }
  }
  if (unitKey.rfind("final:", 0) == 0) {
    const std::string rest = unitKey.substr(6);
    const std::size_t sep = rest.find(':');
    if (sep != std::string::npos) {
      const std::string name = rest.substr(sep + 1);
      if (!name.empty()) return QString::fromStdString(name);
      return QString::fromStdString(rest.substr(0, sep)).toUpper();
    }
    return QString::fromStdString(rest);
  }
  if (unitKey.rfind("in_syllable:", 0) == 0) {
    return QString::fromStdString(unitKey.substr(12));
  }
  if (unitKey.rfind("cross_syllable:", 0) == 0) {
    return QString::fromStdString(unitKey.substr(15));
  }
  return v3UnitLabel(unitKey, track);
}

QString phoneticAxis(const std::string& key) {
  if (key == "flat_retroflex") return L("Flat vs Retroflex (z/c/s ↔ zh/ch/sh)", "平翘舌 (z/c/s ↔ zh/ch/sh)");
  if (key == "front_back_nasal") return L("Front vs Back Nasal (-n ↔ -ng)", "前后鼻音 (-n ↔ -ng)");
  if (key == "initial_nl") return L("Initial n ↔ l", "边鼻音 (n ↔ l)");
  if (key == "initial_fh") return L("Initial f ↔ h", "唇齿舌根 (f ↔ h)");
  if (key == "yu_v") return L("ü / v mapping", "ü / v 映射");
  if (key == "cross_scheme") return L("Cross-scheme transfer", "跨双拼方案迁移干扰");
  if (key == "scheme_variant") return L("Scheme variant slip", "方案变体键位误按");
  return QString::fromStdString(key);
}

} // namespace weakkey::ui::fmt

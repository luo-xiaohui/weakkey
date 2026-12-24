#pragma once

// Formats language-neutral core / storage values into the current UI language.
// The core layer carries no user-facing text; every label shown to users goes through here.

#include "core/canonical_v3.hpp"
#include "core/metrics_engine.hpp"
#include "core/types.hpp"
#include "storage/backup_codec.hpp"

#include <QColor>
#include <QString>
#include <optional>
#include <string>

namespace weakkey::ui {
struct ThemePalette;
}

namespace weakkey::ui::fmt {

QString mode(core::Mode mode);
QString modeForTrack(core::Mode mode, v3::Track track);
QString finger(core::Finger finger);
QString hand(core::Hand hand);
// "Left index" / "左手食指" for the key on the given layout; empty when unknown. Space -> thumb.
QString fingerForKey(char32_t key, core::KeyboardLayoutId layout);
QString relation(core::KeyRelation relation);
// Relation between the expected and the typed key, plus "mostly anticipation" when the confusion
// metadata says most of these slips were the next letter typed early.
QString relationForPair(char32_t target, char32_t typed, core::KeyboardLayoutId layout,
                        const std::optional<core::ConfusionMeta>& meta = std::nullopt);
QString errorKind(core::ErrorKind kind);
QString errorKindTip(core::ErrorKind kind);
QString category(core::BigramCategory category);
QString layout(core::KeyboardLayoutId layout);
QString statsRange(core::StatsRange range);
// The pacer counts keys. Chinese speed counts characters, so it is converted with the keys this very text
// needs. Empty when there is no text to go by.
QString paceText(double wpm, const core::SessionRecord& record);
// One name, tip and colour for each state on every page.
QString focusState(core::FocusState state);
// With the progress of the check, for a single unit.
QString focusStateFull(core::FocusState s, std::size_t checks);
// What "no clear weak ..." is about in this kind of practice.
QString weakUnit(v3::Track track, core::Mode m);
QString focusStateTip(core::FocusState state, std::size_t checks = 0);
QColor focusStateColor(core::FocusState state, const ThemePalette& palette);
core::FocusState focusStateOf(const core::FocusCapsuleVM& capsule);
// One-line "why this focus" tooltip for a focus chip.
QString focusExplanation(const core::FocusExplanation& why);
// "the → tje" style example ("word: expected → typed").
QString errorExample(const core::ErrorExample& example);
QString backupError(storage::BackupErrorCode code, const QString& param = {});
// Visible glyph for a key: "Space" / "空格", "⌫", or the character itself.
QString visibleChar(char32_t c);
// Seconds saved per 1000 words (EN) or 1000 characters (ZH).
// One decimal, "<0.1" for anything smaller.
QString savedSeconds(double seconds);
QString secondsPerThousand(double seconds, bool isChineseTrack = false);
// 6-state v3 focus capsule label.
// Human-readable display label for a v3 weakness unit key.
QString v3UnitLabel(const std::string& unitKey,v3::Track track=v3::Track::En);
// Compact dot label for scatter plots (e.g. "s", "zh", "ing", "∅"); tooltips still use v3UnitLabel.
QString v3ShortLabel(const std::string& unitKey,v3::Track track=v3::Track::En);
// Counted per thousand words, characters or letter groups.
QString secondsPerThousand(double seconds,v3::Track track);
double savedValue(double savedSecPerK,v3::Track track);
QString detailHref(bool letter,const QString& key);
std::optional<std::pair<bool,QString>> parseDetailPath(const QString& path);
// Phonetic confusion axis label.
QString phoneticAxis(const std::string& key);

} // namespace weakkey::ui::fmt

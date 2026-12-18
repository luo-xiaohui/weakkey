#pragma once

// Formats language-neutral core / storage values into the current UI language.
// The core layer carries no user-facing text; every label shown to users goes through here.

#include "core/types.hpp"
#include "storage/backup_codec.hpp"

#include <QString>
#include <optional>

namespace weakkey::ui::fmt {

QString mode(core::Mode mode);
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
QString focusState(core::FocusState state);
// One-line "why this focus" tooltip for a focus chip.
QString focusExplanation(const core::FocusExplanation& why);
// "the → tje" style example ("word: expected → typed").
QString errorExample(const core::ErrorExample& example);
QString backupError(storage::BackupErrorCode code, const QString& param = {});
// Visible glyph for a key: "Space" / "空格", "⌫", or the character itself.
QString visibleChar(char32_t c);
// Seconds saved per 1000 words, e.g. "2.4 s / 1k words".
QString secondsPerThousand(double seconds);

} // namespace weakkey::ui::fmt

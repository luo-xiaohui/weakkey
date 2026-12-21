#pragma once

#include "core/types.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace weakkey::core {

enum class SessionState {
  Ready,
  Running,
  Done
};

struct KeyPressOutcome {
  bool accepted = false;
  bool correct = false;
  bool finished = false;
  bool discardedTooShort = false;
  char32_t typed = '\0';
  char expected = '\0';
  int pos = 0;
};

struct LiveMetrics {
  double elapsedMs=0, speed=0;
  int completedUnits=0;
  v3::SpeedUnit speedUnit=v3::SpeedUnit::Wpm;
  double wpm = 0.0;
  double acc = 1.0;
  int remainingSec = 60;
  std::optional<int> paceDeltaChars; // positive = ahead, negative = behind
  int completedChars = 0;
  int totalChars = 0;
  int streak = 0;
};

class TypingController {
 public:
  using Clock = std::chrono::steady_clock;
  using ClockFn = std::function<Clock::time_point()>;

  explicit TypingController(ClockFn nowFn = &Clock::now);

  void startNewSession(const GeneratedSession& gen, std::optional<double> paceWpm);
  void restartSameText();

  KeyPressOutcome handlePrintableKey(char32_t ch, std::optional<ShiftSide> side={});
  KeyPressOutcome handleBackspace();
  bool checkTestTimeout(); // returns true if 60s timer just expired

  SessionState state() const { return state_; }
  const PreparedText* preparedText() const { return generated_.prepared ? &*generated_.prepared : nullptr; }
  const GeneratedSession& generated() const { return generated_; }
  const SessionRecord& currentRecord() const { return record_; }
  int cursorPos() const { return pos_; }
  const std::vector<std::optional<bool>>& firstTryMarks() const { return firstTry_; }
  bool lastKeyWrong() const { return lastKeyWrong_; }
  bool canAdvanceAfterDone() const;

  LiveMetrics liveMetrics() const;
  int paceTargetPos() const;
  double paceVisualPosition() const;
  SessionRecord finalizeRecord() const;

 private:
  void finishSession(bool forceTestComplete);
  static std::string makeSessionId();
  static int64_t nowEpochMs();

  ClockFn nowFn_;
  GeneratedSession generated_;
  SessionRecord record_;
  SessionState state_ = SessionState::Ready;
  int pos_ = 0;
  bool lastKeyWrong_ = false;
  int streak_ = 0;
  int keyCount_ = 0;
  int okCount_ = 0;
  double correctLatencyMs_ = 0.0;
  int paceCheckCount_ = 0;
  int paceOnTargetCount_ = 0;

  double activeMs_ = 0.0;
  bool hasStart_ = false;
  Clock::time_point t0_{};
  Clock::time_point lastEventTime_{};
  bool hasLastOk_ = false;
  Clock::time_point lastOkTime_{};
  Clock::time_point doneAt_{};

  std::vector<std::optional<bool>> firstTry_;
};

} // namespace weakkey::core

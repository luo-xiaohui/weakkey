#include "core/typing_controller.hpp"
#include "core/metrics_engine.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <random>
#include <string_view>
#include <utility>

namespace weakkey::core {
namespace {

using Clock = TypingController::Clock;

double milliseconds(Clock::duration duration) {
  return std::chrono::duration<double, std::milli>(duration).count();
}

double recordedMs(Clock::duration duration) {
  return std::round(milliseconds(duration) * 10.0) / 10.0;
}

bool testExpired(SessionState state, Mode mode, Clock::time_point started, Clock::time_point now) {
  return state == SessionState::Running && mode == Mode::Test &&
      now - started >= std::chrono::milliseconds(kTestDurationMs);
}

int paceAt(double activeMs, double wpm) {
  const double characters = std::floor(activeMs * wpm * 5.0 / 60000.0);
  return static_cast<int>(std::clamp(characters, 0.0, static_cast<double>(std::numeric_limits<int>::max())));
}

std::string base36(std::uint64_t value) {
  constexpr std::string_view digits = "0123456789abcdefghijklmnopqrstuvwxyz";
  std::string result;
  do {
    result.push_back(digits[value % digits.size()]);
    value /= digits.size();
  } while (value != 0);
  std::reverse(result.begin(), result.end());
  return result;
}

} // namespace

TypingController::TypingController(ClockFn nowFn)
    : nowFn_(nowFn ? std::move(nowFn) : ClockFn{&Clock::now}) {}

void TypingController::startNewSession(const GeneratedSession& gen, std::optional<double> paceWpm) {
  generated_ = gen;
  record_ = {};
  record_.id = makeSessionId();
  record_.mode = gen.mode;
  record_.layout = gen.layout;
  record_.text = gen.text;
  record_.displayText = gen.text;
  if(gen.mode==Mode::Custom)record_.source="temporary";
  if (gen.prepared) {
    record_.text=gen.prepared->targetKeys;
    record_.displayText=gen.prepared->displayText;
    record_.track=gen.scope.track;
    record_.schemeId=gen.scope.schemeId;
    record_.source=gen.mode==Mode::Custom?"temporary":!gen.scope.partitionId.empty()?"sandbox":gen.bankId?"installed":"builtin";
    record_.bankId=gen.bankId;
    record_.bankHash=gen.scope.partitionId.empty()?gen.bankHash:gen.scope.partitionId;
    record_.seed=gen.seed;
    record_.policyVersion=record_.probeVersion=3;
    record_.probePlan=gen.probePlan;
    for (auto& u:gen.prepared->units) {
      record_.units.push_back({R"({"start":)"+std::to_string(u.start)+R"(,"length":)"+std::to_string(u.length)+
        R"(,"end":)"+std::to_string(u.start+u.length)+R"(,"word":)"+std::to_string(u.word)+
        R"(,"syllable":")"+u.syllable+R"("})"});
    }
  }
  record_.parts = gen.parts;
  record_.focus = gen.focus;
  record_.cold = gen.cold;
  record_.manual = gen.manual;
  record_.drill = gen.drill;
  if (gen.mode != Mode::Test && !gen.drill && paceWpm && std::isfinite(*paceWpm) && *paceWpm > 0.0) {
    record_.pace = paceWpm;
  }

  state_ = SessionState::Ready;
  pos_ = 0;
  lastKeyWrong_ = false;
  streak_ = 0;
  keyCount_ = 0;
  okCount_ = 0;
  correctLatencyMs_ = 0.0;
  paceCheckCount_ = 0;
  paceOnTargetCount_ = 0;
  activeMs_ = 0.0;
  hasStart_ = false;
  hasLastOk_ = false;
  firstTry_.assign(record_.text.size(), std::nullopt);
}

void TypingController::restartSameText() {
  startNewSession(generated_, record_.pace);
}

KeyPressOutcome TypingController::handlePrintableKey(char32_t ch, std::optional<ShiftSide> side) {
  KeyPressOutcome outcome;
  outcome.typed = ch;
  outcome.pos = pos_;
  const auto index = static_cast<std::size_t>(pos_);
  if (index < record_.text.size()) outcome.expected = record_.text[index];
  const auto now = nowFn_();
  if (testExpired(state_, record_.mode, t0_, now)) {
    finishSession(true);
    outcome.finished = true;
    outcome.discardedTooShort = state_ == SessionState::Ready;
    return outcome;
  }
  if (state_ == SessionState::Done || !outcome.expected || (ch < ' ' && !(ch=='\n' && record_.track=="code")) || (ch >= 0x7f && ch < 0xa0) ||
      !isUnicodeScalar(ch) ||
      (state_ == SessionState::Ready && (hasStart_ || (ch == ' ' && outcome.expected != ' ')))) return outcome;

  const auto elapsed = hasStart_ ? now - lastEventTime_ : Clock::duration::zero();
  if (!hasStart_) {
    state_ = SessionState::Running;
    hasStart_ = true;
    t0_ = now;
    record_.startedAtMs = nowEpochMs();
  }
  activeMs_ += std::min(milliseconds(elapsed), kLatencyCapMs);
  lastEventTime_ = now;

  outcome.accepted = true;
  outcome.correct = ch == static_cast<unsigned char>(outcome.expected);
  const bool firstTry = !firstTry_[index].has_value();
  if (firstTry) firstTry_[index] = outcome.correct;
  std::optional<double> latency;
  if (outcome.correct && hasLastOk_) latency = recordedMs(now - lastOkTime_);
  record_.events.push_back({pos_, outcome.expected, ch, outcome.correct, firstTry, false,
                            recordedMs(elapsed), latency, recordedMs(now - t0_), side});
  ++keyCount_;
  lastKeyWrong_ = !outcome.correct;
  if (!outcome.correct) {
    streak_ = 0;
    return outcome;
  }

  ++streak_;
  ++okCount_;
  if (latency) correctLatencyMs_ += std::min(*latency, kLatencyCapMs);
  hasLastOk_ = true;
  lastOkTime_ = now;
  if (record_.pace) {
    ++paceCheckCount_;
    if (pos_ + 1 >= paceAt(activeMs_, *record_.pace)) ++paceOnTargetCount_;
    record_.paceKeep = static_cast<double>(paceOnTargetCount_) / paceCheckCount_;
  }
  record_.pos = ++pos_;
  outcome.pos = pos_;
  if (static_cast<std::size_t>(pos_) == record_.text.size()) {
    finishSession(false);
    outcome.finished = true;
    outcome.discardedTooShort = state_ == SessionState::Ready;
  }
  return outcome;
}

KeyPressOutcome TypingController::handleBackspace() {
  KeyPressOutcome outcome;
  outcome.typed = '\b';
  outcome.pos = pos_;
  if (state_ != SessionState::Running) return outcome;
  if (pos_ >= static_cast<int>(record_.text.size())) return outcome;
  const auto now = nowFn_();
  // The UI ignores backspace outcomes. Let its timer report the expiry.
  if (testExpired(state_, record_.mode, t0_, now)) return outcome;

  const auto elapsed = now - lastEventTime_;
  activeMs_ += std::min(milliseconds(elapsed), kLatencyCapMs);
  lastEventTime_ = now;
  outcome.accepted = true;
  outcome.expected = record_.text[static_cast<std::size_t>(pos_)];
  record_.events.push_back({pos_, outcome.expected, '\b', false, false, true,
                            recordedMs(elapsed), std::nullopt, recordedMs(now - t0_)});
  return outcome;
}

bool TypingController::checkTestTimeout() {
  if (!testExpired(state_, record_.mode, t0_, nowFn_())) return false;
  finishSession(true);
  return true;
}

bool TypingController::canAdvanceAfterDone() const {
  return state_ == SessionState::Done &&
      nowFn_() - doneAt_ >= std::chrono::milliseconds(kDoneGuardMs);
}

LiveMetrics TypingController::liveMetrics() const {
  LiveMetrics metrics;
  metrics.completedChars = pos_;
  metrics.totalChars = static_cast<int>(record_.text.size());
  metrics.streak = streak_;
  if (keyCount_) metrics.acc = static_cast<double>(okCount_) / keyCount_;

  if (record_.mode == Mode::Test && hasStart_) {
    const double elapsed = state_ == SessionState::Running
        ? std::clamp(milliseconds(nowFn_() - t0_), 0.0, static_cast<double>(kTestDurationMs))
        : kTestDurationMs;
    metrics.remainingSec = static_cast<int>(std::ceil((kTestDurationMs - elapsed) / 1000.0));
    metrics.wpm = (okCount_ / 5.0) / (std::max(2000.0, elapsed) / 60000.0);
  } else if (correctLatencyMs_ > 0.0) {
    metrics.wpm = ((okCount_ - 1) / 5.0) / (correctLatencyMs_ / 60000.0);
  }
  if (state_ == SessionState::Running && record_.pace) metrics.paceDeltaChars = pos_ - paceTargetPos();
  metrics.elapsedMs=hasStart_?std::max(0.,milliseconds((state_==SessionState::Done?doneAt_:nowFn_())-t0_)):0;
  if(record_.mode==Mode::Test) metrics.elapsedMs=state_==SessionState::Done?kTestDurationMs:std::min(60000.,metrics.elapsedMs);
  if(generated_.prepared && record_.track!="en" && record_.track!="keys") {
    const auto& units=generated_.prepared->units;
    metrics.completedUnits=static_cast<int>(std::upper_bound(units.begin(),units.end(),pos_,
        [](int pos,const PreparedUnit& u){return pos<u.start+u.length;})-units.begin());
  } else metrics.completedUnits=completedUnits(record_);
  metrics.speedUnit=v3::capabilities(record_.track).speedUnit;
  metrics.speed=metrics.speedUnit==v3::SpeedUnit::Wpm?metrics.wpm:
    metrics.elapsedMs>0?metrics.completedUnits*60000./metrics.elapsedMs:0;
  return metrics;
}

double TypingController::paceVisualPosition() const {
  if (!hasStart_ || !record_.pace) return 0.0;
  const auto now = state_ == SessionState::Done ? doneAt_ : nowFn_();
  const double pending = std::clamp(milliseconds(now - lastEventTime_), 0.0, kLatencyCapMs);
  return std::min(static_cast<double>(record_.text.size()), (activeMs_ + pending) * *record_.pace * 5.0 / 60000.0);
}

int TypingController::paceTargetPos() const {
  if (!hasStart_ || !record_.pace) return 0;
  const auto now = state_ == SessionState::Done ? doneAt_ : nowFn_();
  const double pending = std::clamp(milliseconds(now - lastEventTime_), 0.0, kLatencyCapMs);
  return std::min(static_cast<int>(record_.text.size()), paceAt(activeMs_ + pending, *record_.pace));
}

SessionRecord TypingController::finalizeRecord() const {
  return record_;
}

void TypingController::finishSession(bool forceTestComplete) {
  if (state_ != SessionState::Running) return;
  if (forceTestComplete || static_cast<std::size_t>(pos_) == record_.text.size()) {
    // A test that is too short leaves nothing behind.
    if (record_.mode == Mode::Test && pos_ < 10) return restartSameText();
    state_ = SessionState::Done;
    if(record_.mode==Mode::Test && generated_.prepared && !record_.events.empty()) {
      const int last=record_.events.back().pos;
      const auto& units=generated_.prepared->units;
      std::size_t n=0;
      while(n<units.size() && units[n].start<=last) ++n;
      // A partial Chinese word still needs every reading for a later drill.
      if(v3::capabilities(record_.track).isChinese)
        while(n && n<units.size() && units[n].word==units[n-1].word) ++n;
      record_.units.resize(n);
      std::erase_if(record_.probePlan,[last](const auto& row){return decodeProbe(row).start>last;});
    }
    doneAt_ = nowFn_();
  }
}

std::string TypingController::makeSessionId() {
  static const auto nonce = [] {
    std::random_device random;
    return base36(random());
  }();
  static std::atomic_uint64_t sequence{0};
  return base36(static_cast<std::uint64_t>(nowEpochMs())) + "-" + nonce + "-" +
      base36(sequence.fetch_add(1, std::memory_order_relaxed));
}

int64_t TypingController::nowEpochMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::system_clock::now().time_since_epoch()).count();
}

} // namespace weakkey::core

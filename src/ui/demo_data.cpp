#include "ui/demo_data.hpp"

#include "core/keyboard_layout.hpp"
#include "core/metrics_engine.hpp"
#include "core/session_generator.hpp"
#include "core/typing_controller.hpp"
#include "storage/backup_codec.hpp"

#include <QDebug>
#include <QFile>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <map>
#include <random>
#include <string>
#include <utility>

namespace weakkey::ui {

namespace {

using Clock = core::TypingController::Clock;

struct Profile {
  std::map<char, double> letterPenaltyMs{{'b', 78.0}, {'y', 62.0}, {'p', 54.0}, {'v', 46.0},
                                         {'q', 40.0}, {'x', 36.0}, {'k', 28.0}, {'w', 22.0}};
  std::map<std::string, double> bigramPenaltyMs{{"ed", 85.0}, {"ce", 70.0}, {"un", 58.0}, {"my", 52.0},
                                                {"br", 48.0}, {"ol", 44.0}, {"ki", 40.0}};
  std::map<char, double> errorRate{{'b', 0.085}, {'y', 0.065}, {'v', 0.05}, {'p', 0.045}, {'x', 0.04}};
};

char wrongKeyFor(char target, std::mt19937& rng) {
  std::array<char, 26> neighbours{};
  std::size_t count = 0;
  for (char c = 'a'; c <= 'z'; ++c) {
    if (c != target && core::KeyboardLayout::areAdjacent(static_cast<unsigned char>(target),
                                                         static_cast<unsigned char>(c))) {
      neighbours[count++] = c;
    }
  }
  if (count == 0) return target == 'e' ? 'r' : 'e';
  std::uniform_int_distribution<std::size_t> pick(0, count - 1);
  return neighbours[pick(rng)];
}

} // namespace

std::vector<core::SessionRecord> buildDemoSessions(int64_t nowEpochMs) {
  QFile fixture(QStringLiteral(":/demo/ui_demo.json"));
  if (fixture.open(QIODevice::ReadOnly)) {
    auto parsed = storage::BackupCodec::parseBackupJson(fixture.readAll().toStdString());
    if (parsed.ok() && parsed.sessions.size() == 26 && parsed.invalidSkipped == 0) {
      const auto latest = std::max_element(parsed.sessions.begin(), parsed.sessions.end(),
                                           [](const auto& left, const auto& right) {
                                             return left.startedAtMs < right.startedAtMs;
                                           });
      const int64_t offset = nowEpochMs - 25 * 60 * 1000 - latest->startedAtMs -
                             core::MetricsEngine::computeSummary(*latest).durationMs;
      for (auto& session : parsed.sessions) session.startedAtMs += offset;
      return std::move(parsed.sessions);
    }
  }
  qWarning("WeakKey: demo resource unavailable or invalid, generating fallback sessions");
  std::mt19937 rng(20261217u);
  std::normal_distribution<double> jitter(0.0, 22.0);
  std::uniform_real_distribution<double> unit(0.0, 1.0);
  const Profile profile;

  Clock::time_point now = Clock::time_point{} + std::chrono::hours(24);
  core::TypingController controller([&now] { return now; });

  core::AppSettings settings;
  settings.len = 30;
  std::vector<core::SessionRecord> sessions;

  constexpr int kSessions = 26;
  const std::array<core::Mode, kSessions> plan{
      core::Mode::Letter, core::Mode::Letter, core::Mode::Letter,  // calibration
      core::Mode::Letter, core::Mode::Letter, core::Mode::Bigram, core::Mode::Letter, core::Mode::Test,
      core::Mode::Bigram, core::Mode::Letter, core::Mode::Letter, core::Mode::Bigram, core::Mode::Letter,
      core::Mode::Test,   core::Mode::Bigram, core::Mode::Letter, core::Mode::Bigram, core::Mode::Letter,
      core::Mode::Letter, core::Mode::Bigram, core::Mode::Test,   core::Mode::Letter, core::Mode::Bigram,
      core::Mode::Letter, core::Mode::Bigram, core::Mode::Letter};
  const int64_t spanMs = 14LL * 24 * 3600 * 1000;

  for (int i = 0; i < kSessions; ++i) {
    const double progress = static_cast<double>(i) / (kSessions - 1);
    settings.mode = plan[static_cast<std::size_t>(i)];
    const auto agg = core::MetricsEngine::aggregate(sessions);
    const auto impact = core::MetricsEngine::computeImpact(sessions);
    auto generator = core::createSessionGenerator(settings.mode);
    core::GeneratorContext ctx{settings, sessions, agg, impact, rng};
    const auto gen = generator->generate(ctx);
    if (gen.text.empty()) continue;
    controller.startNewSession(gen, std::nullopt);

    const double skill = 1.0 - 0.45 * progress;  // weak spots shrink over two weeks
    const double base = 172.0 - 26.0 * progress;
    char previous = ' ';
    for (std::size_t pos = 0; pos < gen.text.size() * 2; ++pos) {
      const int cursor = controller.cursorPos();
      if (cursor >= static_cast<int>(gen.text.size()) || controller.state() == core::SessionState::Done) break;
      const char target = gen.text[static_cast<std::size_t>(cursor)];
      double latency = base + jitter(rng);
      if (previous == ' ' && target != ' ') latency += 58.0;  // word-initial pause
      if (auto it = profile.letterPenaltyMs.find(target); it != profile.letterPenaltyMs.end()) {
        latency += it->second * skill;
      }
      if (core::isLowerLetter(previous) && core::isLowerLetter(target)) {
        const std::string bigram{previous, target};
        if (auto it = profile.bigramPenaltyMs.find(bigram); it != profile.bigramPenaltyMs.end()) {
          latency += it->second * skill;
        }
      }
      latency = std::clamp(latency, 70.0, 900.0);
      double errP = 0.011;
      if (auto it = profile.errorRate.find(target); it != profile.errorRate.end()) errP = it->second * skill;
      if (core::isLowerLetter(target) && unit(rng) < errP) {
        now += std::chrono::milliseconds(static_cast<int>(latency * 0.8));
        controller.handlePrintableKey(static_cast<unsigned char>(wrongKeyFor(target, rng)));
        latency = 240.0 + jitter(rng);
      }
      now += std::chrono::milliseconds(static_cast<int>(latency));
      const auto outcome = controller.handlePrintableKey(static_cast<unsigned char>(target));
      previous = target;
      if (outcome.finished) break;
    }
    if (controller.state() == core::SessionState::Running) {
      now += std::chrono::seconds(61);
      controller.checkTestTimeout();
    }
    if (controller.state() != core::SessionState::Done) continue;
    auto record = controller.finalizeRecord();
    // Spread the history over the last two weeks, ending ~25 minutes ago.
    record.startedAtMs = nowEpochMs - spanMs + static_cast<int64_t>(progress * static_cast<double>(spanMs)) -
                         25LL * 60 * 1000;
    record.id = "demo-" + std::to_string(i + 1);
    sessions.push_back(std::move(record));
    now += std::chrono::minutes(3);
  }
  return sessions;
}

} // namespace weakkey::ui

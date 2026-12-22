// Scripted window tours behind --smoke-test, --capture-shots and --capture-v3-samples.
#pragma once

#include <QString>

#include <optional>

class QApplication;

namespace weakkey::ui {

class MainWindow;

// Both return a process exit code. They expect an isolated database and settings.
int captureSamples(QApplication& app, MainWindow& window, const QString& outDir);
int exerciseViews(QApplication& app, MainWindow& window, const std::optional<QString>& shotsDir);

}  // namespace weakkey::ui

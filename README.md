# WeakKey Native v1.1.0 (C++20 / Qt 6 · macOS & Windows)

> 一款基于 **ISO C++20**、**SQLite3** 与 **Qt 6 Widgets** 构建的双平台自适应打字弱点训练原生桌面应用，支持 **macOS** 与 **Windows 10/11 x64**，提供毫秒级击键诊断、自适应领跑、真实时间戳逐键回放与本地持久化复盘能力。

[![C++20](https://img.shields.io/badge/C%2B%2B-20-blue.svg)](#技术栈与面向对象设计实践)
[![Qt 6](https://img.shields.io/badge/Qt-6%20Widgets-41CD52.svg)](#三层解耦架构)
[![SQLite3](https://img.shields.io/badge/Storage-SQLite3%20WAL-003B57.svg)](#三层解耦架构)
[![Platforms](https://img.shields.io/badge/Platform-macOS%20%7C%20Windows%20x64-E8892F.svg)](#快速开始)
[![Version](https://img.shields.io/badge/Release-v1.1.0-2F9E5B.svg)](#快速开始)

---

## 快速开始

### Windows 10 / 11 x64（便携版，解压即用）

1. 获取 `WeakKey-1.1.0-windows-x64.zip`（内置静态 SQLite 3.55.0 与全部所需 Qt 6 / MSVC 运行库，**无需安装 Qt、SQLite 或 vcpkg**）。
2. **完整解压**到任意目录（完全支持中文与含空格路径），保持同目录的 DLL 与 `platforms/` 子目录完整。
3. 双击 `WeakKey.exe` 即可使用。默认数据库保存在 `%LOCALAPPDATA%\WeakKeyNative\WeakKey\weakkey.sqlite3`（实际路径可在「导出 / 导入」窗口查看）。

### macOS

1. 打开编译产物 `build/WeakKey.app`（`open build/WeakKey.app`），或直接运行 `./build/WeakKey.app/Contents/MacOS/WeakKey`。
2. 换机或备份前，在顶栏点击「导出 / 导入」导出标准完整备份 JSON。

---

## 项目概览与核心特性

传统打字软件通常只反馈全局 WPM 与总准确率，训练过程容易反复练习已经熟练的高频键。**WeakKey Native** 将每次击键的毫秒级延迟、首试正误与物理指法映射纳入统计模型，构建「**1. 精准诊断 → 2. 定向出题 → 3. 自适应领跑 → 4. 20 词错词短训 → 5. 自动毕业/轮换**」的五步个人训练闭环，并配套六大统计复盘视图：

- **精确到毫秒的击键度量与防误判状态机**：基于 `std::chrono::steady_clock` 的三态状态机（`Ready` / `Running` / `Done`），保留全部原始击键并锁定每位置首试结果；练习 WPM 对单次间隔 2000 ms 封顶、词内延迟均值剔除 `≥ 2000 ms` 停顿，60 s 测速实时与最终均按净总时长计算（360 词缓冲防提前耗尽）；内置 `ahead` 抢打防双计错、词池充足时 70% 目标词 + 30% 全词库探针词（普通练习每词严格最多 2 次）、500 ms 完赛防误翻保护，以及保留一位小数的达标判定。
- **五步弱点影响分模型**：按半衰期 8 组做指数衰减；区分同键 / 同指 / 同手 / 交替四类物理指法加权中位数基准（样本 `< 20` 回退全局）；采用 `k = 10` 经验贝叶斯平滑；按有效纠错样本估算纠错代价（27 组样本为 `449.5 ms`，不足回退 `450 ms`）；结合英语二元组词频折算为 `freq × (exLat + exErr) ÷ 1000`（每千词潜在时间损失秒数）。
- **分模式自适应领跑与焦点轮换**：
  - `autoPace`：同模式 `≥ 2` 组取最近 5 组中位数（否则跨模式取近 5 组，无记录默认 `40 WPM`）；统一裁剪至 `[max(15, round(base × 0.92)), max(lower, round(base × 1.18))]`；未达标按 `0.95` 降速，达标且回到基准时回弹，同档连续 2 组准确率 `≥ 目标 + 1%` 时按 `max(+2 WPM, ×1.05)` 提速。
  - `focusStatus`：单字母聚焦 Top 3、组合聚焦 Top 4；达标自动标记 `Done` 并排除 6 组，连续 4 组停滞或专注达 8 组进入 `Rest` 休眠冷却 4 组。
- **物理指法错因归因、结构化混淆与节奏分析**：内置 5 行 ANSI 键位与八指映射表，将首错按优先级归为 7 类 `ErrorKind`（抢打、重复、同指、邻键、同手、跨手、其他），提供 **Top-12 应打 × Top-10 实打 + 其他列**混淆矩阵、详情弹窗 Top-6 结构化 `ConfusionEntry` 错法清单，以及统一的词内卡顿阈值与归一化节奏四分位距 `rhythmIqr`。
- **零第三方图表库的 `QPainter` 可视化与双端原生体验**：打造暖橙色深浅双主题（浅色 `#e8892f` / 深色 `#f0953a`，深色模式自动同步 Windows DWM 与 macOS 原生标题栏），手写 5 个高分屏抗锯齿自定义控件（共 **3,400 行** `.cpp` 代码）与原生圆角 `MetricTile` 指标卡：
  - **趋势图交互**：Fritsch–Carlson 单调样条平滑曲线，支持滚轮缩放、`Shift + 滚轮`/拖拽/键盘平移、点击钉住卡片、双击复位、**切换主题保留视口状态**，并支持「整组 / 探针」统计口径切换。
  - **散点图交互**：真实坐标零抖动原位 `+N` 聚点；**单击**切换专练焦点并弹出完整快照一键撤销条，**长按 380 ms** 转满径向暖橙进度环打开详情弹窗（同时支持右键菜单与 `Enter` 兜底）。
  - **真实节奏回放与历史复盘**：完赛后及历史「记录」页均支持「快速复盘 / 真实 `tsMs` 节奏回放（`0.5× / 1× / 2× / 4×`）」联动虚拟键盘实时闪烁；`DetailDialog` 支持 `← 返回` 栈、`Backspace` / `Alt+←` / `⌘[` 与鼠标侧键逐级退回。
  - **数据可靠性与跨平台细节**：SQLite3 WAL + RAII 事务 + `user_version` 高版本保护；完赛写库失败或启动降级内存模式时自动保留至待保存队列并提示「重试保存 / 导出完整备份」与退出确认；Windows 与 macOS 分别原生适配键帽（`Backspace/Enter/Win/Alt` vs `delete/return/⌘/⌥`）、微软雅黑/`Consolas` 与苹方/`Menlo` 字体、Per-Monitor V2 高分屏、真实 Caps Lock 锁态、中文输入法组合拦截，以及一键**在访达 / 资源管理器中显示**导出文件。
  - **全局快捷键**：`Ctrl/⌘+1` 练习、`Ctrl/⌘+2` 统计、`Ctrl/⌘+Shift+1..6` 统计子页、`Ctrl/⌘+E` 导入导出、`Ctrl/⌘+,` 显示设置、`Esc` 重来、`Tab` 换组。

---

## 三层解耦架构

项目在 `CMakeLists.txt` 中通过静态库边界实现严格的关注点分离：**`weakkey_core` 与 `weakkey_storage` 均保持 0 行 Qt 代码**，仅对 UI 目标启用目标级 `AUTOMOC`。

```mermaid
flowchart TB
    subgraph L3["Layer 3 · UI 与可视化层（Qt 6 Widgets，目标级 AUTOMOC）"]
        App["WeakKey 可执行程序\nmain.cpp / MainWindow\nPracticeView / StatsView\nDetailDialog / DataDialog"]
        Widgets["weakkey_widgets 静态库\nThemeManager + MetricTile + 5 个 QPainter 控件\nTypingCanvasWidget / KeyboardHeatmapWidget\nScatterPlotWidget / TrendChartWidget / MiniSparklineWidget"]
    end

    subgraph L2["Layer 2 · 持久化与编解码层（纯 C++20，0 Qt 依赖）"]
        Storage["weakkey_storage 静态库\nISessionRepository / SqliteSessionRepository\nInMemorySessionRepository / SqliteDb·Stmt·Transaction\nBackupCodec / mini_json"]
    end

    subgraph L1["Layer 1 · 算法与状态机内核（纯 ISO C++20，0 Qt 依赖）"]
        Core["weakkey_core 静态库\nTypingController / MetricsEngine\nAdaptiveEngine / ISessionGenerator 策略族\nKeyboardLayout / WordBank"]
    end

    subgraph Tests["自动化测试（CTest，0 GUI 依赖）"]
        T1["core_algorithms\n(test_core_algorithms.cpp)"]
        T2["storage_and_regression\n(test_storage_and_regression.cpp)"]
    end

    App --> Widgets
    App --> Storage
    Widgets --> Core
    Storage --> Core
    T1 --> Core
    T2 --> Storage
```

### 模块目录说明

| CMake 目标 | 路径 | 依赖 | 核心职责 |
| :--- | :--- | :--- | :--- |
| `weakkey_core` | `src/core/` | 仅 ISO C++20 标准库 | 词库（1,055 词 + 400 二元组词频）、ANSI 双平台键位与物理指法模型、击键统计与影响分引擎、自适应焦点与领跑、多模式出题器、三态打字状态机 |
| `weakkey_storage` | `src/storage/` | `weakkey_core` + `SQLite3`（支持内置静态 `third_party/sqlite3`） | 仓储接口、SQLite3 WAL 持久化与 RAII 事务封装、自研 `mini_json` 解析/序列化、标准 JSON 备份导入导出与 CSV/摘要导出 |
| `weakkey_widgets` | `src/ui/theme_manager.*`<br>`src/ui/widgets/` | `weakkey_core` + `Qt6::Widgets` | 全局暖橙主题、原生标题栏同步、原生圆角 `MetricTile` 与 5 个零第三方依赖的 `QPainter` 自绘控件（共 3,400 行 `.cpp`） |
| `WeakKey` | `src/main.cpp`<br>`src/ui/main_window.*`<br>`src/ui/views/`, `src/ui/dialogs/` | `weakkey_widgets` + `weakkey_storage` + `Qt6::Widgets` | CLI 参数解析、`--smoke-test` / `--capture-shots`、写库失败队列保护、主窗口、练习视图、六标签统计视图、详情与数据弹窗 |

---

## 技术栈与面向对象设计实践

| 维度 | 具体实现 | 对应源码位置 |
| :--- | :--- | :--- |
| **策略模式 + 简单工厂** | `ISessionGenerator` 派生 `LetterSessionGenerator`、`BigramSessionGenerator`、`StandardTestGenerator`（由 `createSessionGenerator(Mode)` 返回 `std::unique_ptr`），以及由 `PracticeView` 直接构造的 `DrillSessionGenerator` | `src/core/session_generator.hpp`<br>`src/ui/views/practice_view.cpp` |
| **仓储模式** | `ISessionRepository` 抽象持久化层，支持 `SqliteSessionRepository` 与 `InMemorySessionRepository`（用于单测及数据库不可写时的优雅降级） | `src/storage/session_repository.hpp`<br>`src/main.cpp` |
| **多态自绘引擎** | 5 个自定义可视化控件继承 `QWidget` 并重写 `paintEvent`，零第三方图表依赖（共 3,400 行 `.cpp`） | `src/ui/widgets/` |
| **RAII 资源与事务管理** | `SqliteDb`（`shared_ptr<sqlite3>` + `SQLITE_OPEN_FULLMUTEX` + `busy_timeout(5000)`）、`SqliteStmt`（`unique_ptr` 自定义删除器）、`SqliteTransaction`（`BEGIN IMMEDIATE` + 析构自动 `rollback()`），全部禁止拷贝、支持移动 | `src/storage/sqlite_raii.hpp` |
| **信号槽 + 局部静态单例** | `WordBank::instance()` 与 `ThemeManager::instance()` 采用函数内局部静态单例；主题变更与散点事件通过 Qt 信号槽解耦通知 | `src/core/word_bank.hpp`<br>`src/ui/theme_manager.hpp` |
| **时钟依赖注入** | `TypingController` 基于 `std::chrono::steady_clock`，支持通过 `ClockFn` 注入虚拟时钟，覆盖 `59,999/60,000 ms` 边界，核心套件毫秒级完成 | `src/core/typing_controller.hpp`<br>`tests/test_core_algorithms.cpp` |
| **现代 C++20 实践** | `std::variant` 实现零依赖 `mini_json`（7 种类型）、`std::span` 零拷贝历史视图、`std::optional`、`std::string_view`、`enum class`、`std::source_location`；AppleClang（`-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion`）与 MSVC（`/W4 /utf-8 /permissive-`）双端零警告 | `src/storage/mini_json.hpp`<br>`src/core/types.hpp`<br>`tests/` |

---

## 开发者构建与打包

### 环境要求

- **CMake** >= 3.21（提供 `CMakePresets.json`）
- **C++20 编译器**：AppleClang 15+ / GCC 12+ / MSVC 2022
- **SQLite3**：macOS/Linux 自动复用系统库；Windows 默认自动编译仓库内置官方公有领域 `third_party/sqlite3`（SQLite 3.55.0），无需安装 vcpkg
- **Qt 6**（`Qt6::Widgets` 模块；仅当 `WEAKKEY_BUILD_UI=ON` 时需要）

### Windows（MSVC 2022 一键构建、自检与便携打包）

```powershell
# 自动完成 MSVC Release 编译、CTest、windeployqt 精简部署、中文路径隔离冒烟验证与 ZIP 打包
.\scripts\build-windows.ps1 -QtRoot "C:\Qt\6.8.3\msvc2022_64" -CaptureShots
```

或使用 CMake Preset 手动编译：

```powershell
cmake --preset windows-msvc-release -DCMAKE_PREFIX_PATH="C:\Qt\6.8.3\msvc2022_64"
cmake --build build/windows-msvc-release --config Release --parallel
ctest --test-dir build/windows-msvc-release -C Release --output-on-failure
```

### macOS（Homebrew）

```bash
brew install cmake qtbase
cmake --preset macos-release
cmake --build build/macos-release -j
open build/macos-release/WeakKey.app
```

### 无头核心层与测试（无需安装 Qt 6）

```bash
cmake --preset headless-test
cmake --build build/headless-test -j
ctest --test-dir build/headless-test --output-on-failure
```

---

## 自动化测试与回归验证

```bash
ctest --test-dir build --output-on-failure
```

- **`core_algorithms`**：验证双平台 ANSI 键位与 7 类错因归因、1,055 词库与 400 二元组词频、聚合/影响分/结构化 Top-6 `ConfusionEntry`/统一卡顿阈值、焦点生命周期、领跑上下限裁剪、稀缺词池上限、`ISessionGenerator` 策略族，以及 `ClockFn` 虚拟时钟 `499/500 ms` 与 `59,999/60,000 ms` 边界。
- **`storage_and_regression`**：验证 `mini_json` Unicode/代理对与异常拒收、`SqliteDb`/`SqliteStmt`/`SqliteTransaction` 移动语义与触发器模拟写库中途失败回滚、WAL 与 `user_version` 高版本/v0 列完整度保护、UTF-8 中文路径 SQLite 持久化，以及随仓库提供的合成基准固件 `tests/fixtures/synthetic_regression.json` 全链路回归；当本机存在 27 组 / 7,351 次真实样本备份时自动追加运行全量黄金回归（字母首错率 `3.15%`、词内均值 `193.8 ms`、Letter 领跑 `52 WPM` / Bigram `56 WPM`）。

---

## 命令行参数（CLI Flags）

| 参数 | 说明 | 示例 |
| :--- | :--- | :--- |
| `--version` | 输出当前版本号（`WeakKey 1.1.0`）并退出 | `--version` |
| `--db <path>` | 指定自定义 SQLite3 数据库路径（完整支持 UTF-8 中文与空格路径） | `--db "练习 数据/记录.sqlite3"` |
| `--import <json_path>` | 启动时自动导入标准 WeakKey 备份 JSON（支持幂等去重） | `--import tests/fixtures/synthetic_regression.json` |
| `--theme <mode>` | 覆盖当前主题模式，可选 `light`、`dark`、`auto` | `--theme dark` |
| `--smoke-test` | 自动化隔离自检（隔离 `QSettings`，验证启动与核心视图切换后退出） | `--smoke-test` |
| `--capture-shots <dir>` | 无人工干预自动渲染并导出 10 张浅色/深色全界面截图后退出 | `--capture-shots presentation/assets/screenshots` |

---

## 双平台界面预览

以下截图均由应用内置 `--capture-shots` 命令在双平台真机环境下直接渲染生成：

| macOS 练习主界面（浅色） | Windows x64 实机界面（原生键帽） |
| :---: | :---: |
| ![macOS 练习浅色](presentation/assets/screenshots/01_practice_light.png) | ![Windows 实机练习浅色](presentation/assets/screenshots_win/01_practice_light.png) |

| macOS 练习主界面（深色） | 统计总览（原生圆角 MetricTile） |
| :---: | :---: |
| ![macOS 练习深色](presentation/assets/screenshots/09_practice_dark.png) | ![统计总览](presentation/assets/screenshots/02_stats_overview_light.png) |

| 历史趋势（缩放 / 钉住 / 探针口径） | 字母弱点散点（深色模式） |
| :---: | :---: |
| ![历史趋势](presentation/assets/screenshots/03_stats_trend_light.png) | ![字母弱点散点深色](presentation/assets/screenshots/10_stats_letters_dark.png) |

| 双字母组合散点（Bigrams） | 物理指法错因归因与混淆矩阵（Errors） |
| :---: | :---: |
| ![双字母组合散点](presentation/assets/screenshots/05_stats_bigrams_light.png) | ![错因归因与混淆矩阵](presentation/assets/screenshots/06_stats_errors_light.png) |

| 历史记录列表（支持真实节奏回放） | 单项下钻详情弹窗（结构化错法与返回栈） |
| :---: | :---: |
| ![历史记录列表](presentation/assets/screenshots/07_stats_records_light.png) | ![单项下钻详情](presentation/assets/screenshots/08_detail_dialog_light.png) |

---

## 许可与致谢

本项目为 C++ 面向对象程序设计课程作业，采用纯 ISO C++20、SQLite3（公有领域）与 Qt 6 Widgets 独立原生实现。

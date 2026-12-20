<p align="center">
  <img src="resources/AppIcon.png" alt="WeakKey 图标" width="84" height="84" />
</p>

<h1 align="center">WeakKey</h1>

<p align="center">
  <strong>别再反复练习你已经很熟的键位。</strong><br />
  面向 <strong>macOS</strong>、<strong>Windows</strong> 与 <strong>HTML 网页端</strong>的本地优先自适应打字弱点训练器，将每个字母与组合的弱点换算为<strong>“每千词拖慢你几秒”</strong>。
</p>

<p align="center">
  <a href="README.md">English</a> · <a href="README_zh.md"><strong>简体中文</strong></a>
</p>

<p align="center">
  <a href="https://github.com/luo-xiaohui/weakkey/actions/workflows/ci.yml"><img src="https://img.shields.io/github/actions/workflow/status/luo-xiaohui/weakkey/ci.yml?branch=main&label=CI" alt="CI" /></a>
  <a href="https://github.com/luo-xiaohui/weakkey/releases/latest"><img src="https://img.shields.io/badge/Release-v2.0.2-e8892f" alt="Release v2.0.2" /></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-MIT-2f9e5b" alt="MIT License" /></a>
  <img src="https://img.shields.io/badge/Platforms-macOS%20%7C%20Windows%20%7C%20Web-1d1d1f" alt="Platforms" />
</p>

<p align="center">
  <a href="https://luo-xiaohui.github.io/weakkey/"><strong>▶ 浏览器直接试玩</strong></a> &nbsp;·&nbsp;
  <a href="https://github.com/luo-xiaohui/weakkey/releases/latest"><strong>⬇ 下载 macOS（Apple Silicon .dmg）</strong></a> &nbsp;·&nbsp;
  <a href="https://github.com/luo-xiaohui/weakkey/releases/latest"><strong>⬇ 下载 Windows x64（便携 .zip）</strong></a>
</p>

---

## 界面预览

| 练习主界面（浅色） | 练习主界面（深色） |
| :---: | :---: |
| ![WeakKey 练习浅色](docs/screenshots/01_practice_light.png) | ![WeakKey 练习深色](docs/screenshots/09_practice_dark.png) |

| 统计总览与进步对比 | 字母弱点散点与手动专练 |
| :---: | :---: |
| ![WeakKey 总览](docs/screenshots/02_stats_overview_light.png) | ![WeakKey 字母散点](docs/screenshots/04_stats_letters_light.png) |

---

## 为什么选择 WeakKey？

多数打字软件只反馈总 WPM 与准确率，练完仍然不知道真正拖后腿的是哪几个键；或者采用随机假词训练，超过 50 WPM 后难以迁移到真实英文输入。

WeakKey 精确记录每次击键的毫秒延迟与首试正误，将每个双字母组合与自身所属的**物理指法类别基线**（同键连击、同指跨键、同手不同指、左右交替）对比，经经验贝叶斯平滑后乘以真实英语词频，折算为有物理意义的指标：

```text
弱点影响分（秒 / 千词）= 二元组词频 ×（耗时超出 + 出错折算耗时）÷ 1,000
```

随后用**真实英文常用词**自动组题（70% 针对高影响瓶颈 + 30% 随机**探针词**检验无偏迁移），练达标自动**毕业**，遇到平台期自动**暂休轮换**。

| 工具 | 核心强项 | WeakKey 的差异化 |
| :--- | :--- | :--- |
| **Monkeytype** | 极高颜值、测速生态、丰富社区 | 量化每个字母/组合**每千词拖慢几秒**，自动挑选并轮换训练焦点 |
| **Keybr** | 零基础逐字母自适应解锁 | 全程**真实英文单词** + 二元组级诊断 + 物理指法基线 + 探针无偏校验 |
| **Ngram Type** | 预设高频 N-gram 强化 | 自动个人诊断、7 类物理错因归因、动态领跑与达标自动毕业 |

---

## 核心特性

- **可解释的弱点影响分模型**：半衰期 8 组指数衰减、4 类物理指法加权中位数基准、经验贝叶斯平滑（`k = 10`）与真实英语词频折算（`秒 / 千词`）。
- **真实词闭环训练**：3 组冷启动校准 → 揭晓 Top 3 瓶颈 → 70% 目标词 + 30% 探针词 → 20 词错词短训 → 达标毕业与停滞休眠轮换。
- **4 种物理键位布局**：完整内置 **QWERTY**、**Colemak**、**Colemak-DH** 与 **Dvorak** 的键位几何、八指归属与错因归类，按每组实际布局独立记录。
- **自定义文本模式（严格隔离）**：支持粘贴任意英文段落（可选保留大小写与标点），默认仅内存练习且通过 `TrainingPolicy` 严格隔离，绝不污染自适应弱点模型。
- **7 类物理错因与混淆矩阵**：自动将首试错键归因为*抢打下一键*、*重复上一键*、*同指错排*、*邻键误触*、*同手错指*、*左右手混淆*或*其他错误*。
- **交互式图表与真实节奏回放**：单调样条趋势图（缩放、平移、固定卡片、`整组 / 探针` 切换）、弱点散点图（单击专练与撤销、长按或右键下钻详情）以及联动屏幕键盘闪烁的 `tsMs` 真实节奏回放。
- **中英双语零重启热切换**：macOS、Windows、HTML 网页三端均支持即时切换 English / 简体中文，不中断当前打字、计时与回放。
- **100% 本地优先与三端数据互通**：零联网代码、零遥测、零账号。三端共用无损 v2 JSON 备份格式自由迁移，同时支持导出 19 列原始击键 CSV。
- **内置演示数据模式**：首次打开可一键点击**载入演示数据体验**，纯内存预览全部统计图表与交互，绝不写入本地真实数据库。

---

## 安装与使用

### macOS（Apple Silicon，macOS 13.3+）
1. 前往 [GitHub Releases](https://github.com/luo-xiaohui/weakkey/releases/latest) 下载 `WeakKey-2.0.2-macos-arm64.dmg`。
2. 打开镜像将 `WeakKey.app` 拖入「应用程序（`/Applications`）」。
3. **首次打开说明**：开源发布包采用本地 ad-hoc 签名（未经过 Apple 付费公证）。如遇 Gatekeeper 拦截，右键 `WeakKey.app` 选择**打开**，或在「系统设置 → 隐私与安全性」中点击**仍要打开**。
4. 本地数据库路径：`~/Library/Application Support/WeakKey/WeakKey/weakkey.sqlite3`（首次启动会自动从旧版 `WeakKeyNative` 静默迁移，零数据丢失）。

### Windows 10 / 11（x64 便携版）
1. 前往 [GitHub Releases](https://github.com/luo-xiaohui/weakkey/releases/latest) 下载 `WeakKey-2.0.2-windows-x64.zip`。
2. **完整解压**到任意目录（完整支持中文与空格路径），双击 `WeakKey.exe` 即可运行。
3. **首次打开说明**：未签名二进制可能触发 Windows SmartScreen 提示（点击「更多信息 → 仍要运行」），可用 `SHA256SUMS.txt` 核验完整性。
4. 本地数据库路径：`%LOCALAPPDATA%\WeakKey\WeakKey\weakkey.sqlite3`（首次启动会自动从旧版 `WeakKeyNative` 迁移）。

### HTML 网页版（在线即玩或单文件离线）
- 直接访问 [GitHub Pages 在线版](https://luo-xiaohui.github.io/weakkey/)，或在 [Releases](https://github.com/luo-xiaohui/weakkey/releases/latest) 下载单文件 `WeakKey-2.0.2-web-offline.html` 双击离线打开——零服务器、零 CDN、零外部请求。

---

## 隐私与数据主权

WeakKey **不含任何联网代码**（Windows 发布包经 CI 断言零 `Qt6Network.dll`，macOS 应用包经 `otool -L` 审计）。所有练习记录仅保存在本地 SQLite3（桌面端）或 IndexedDB（网页端）。详见 [PRIVACY.md](PRIVACY.md) 与 [docs/backup-format.md](docs/backup-format.md)。

---

## 从源码构建

<details>
<summary>macOS、Windows、Linux、无头 C++20 测试与网页单文件构建</summary>

### 环境要求
- CMake >= 3.21、C++20 编译器（AppleClang 15+ / GCC 12+ / MSVC 2022）
- Qt 6（仅需 `Qt6::Widgets`；运行 `headless-test` 无需安装 Qt）
- Node.js >= 20（用于构建与测试 HTML 网页版）

### 无头核心与存储测试（零 Qt 依赖）
```bash
cmake --preset headless-test
cmake --build --preset headless-test -j
ctest --preset headless-test --output-on-failure
```

### macOS（Apple Silicon）
```bash
brew install cmake qtbase
cmake --preset macos-arm64-release
cmake --build --preset macos-arm64-release -j
ctest --preset macos-arm64-release --output-on-failure
open build/macos-arm64-release/WeakKey.app
# 生成独立 .dmg 发布包：
./scripts/build-macos.sh
```

### Windows（MSVC 2022 x64）
```powershell
.\scripts\build-windows.ps1 -QtRoot "C:\Qt\6.8.3\msvc2022_64"
```

### Linux
```bash
cmake -B build/linux-release -DCMAKE_BUILD_TYPE=Release
cmake --build build/linux-release -j
ctest --test-dir build/linux-release --output-on-failure
```

### HTML 网页版
```bash
node scripts/build-web.mjs
node web/tests/parity.test.mjs
```

</details>

---

## 技术文档

- [架构设计文档](docs/ARCHITECTURE.md) — 三层零 Qt C++20 内核、自绘 `QPainter` 控件与零框架模块化网页架构
- [算法规范文档](docs/ALGORITHM.md) — 五步弱点影响分公式、指法基线、焦点轮换、自动领跑与 `TrainingPolicy` 隔离
- [跨端备份格式规范](docs/backup-format.md) — v2 JSON 协议、旧版兼容与 19 列 CSV 导出
- [词库与二元组频率来源](docs/data-sources.md)
- [参与贡献](CONTRIBUTING.md) · [隐私声明](PRIVACY.md)

---

## 开源许可与致谢

- **WeakKey** 自有源码采用 [MIT License](LICENSE) 开源。
- 桌面发布包动态链接未经修改的 **Qt 6** 库（遵循 **LGPL-3.0**）、内置公有领域 **SQLite 3.55.0**，Windows 便携包附带应用本地 MSVC 运行库。完整许可与替换库指引详见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) 与 [`licenses/`](licenses/)。
- 致谢 [Monkeytype](https://github.com/monkeytypegame/monkeytype)、[Keybr](https://www.keybr.com/) 与 [Ngram Type](https://github.com/ranelpadon/ngram-type) 在打字训练工具领域的探索与启发。

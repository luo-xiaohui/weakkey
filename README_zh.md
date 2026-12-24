<p align="center">
  <img src="resources/AppIcon.png" alt="" width="88" height="88" />
</p>

<h1 align="center">WeakKey</h1>

<p align="center">
  找出拖慢你打字的那几个键，<br />
  再围着它们给你出题。
</p>

<p align="center">
  <a href="https://luo-xiaohui.github.io/weakkey/"><strong>打开网页直接用</strong></a>
  &nbsp;·&nbsp;
  <a href="https://github.com/luo-xiaohui/weakkey/releases/latest"><strong>下载 macOS / Windows 版</strong></a>
  &nbsp;·&nbsp;
  <a href="README.md">English</a>
</p>

<p align="center">
  <a href="https://github.com/luo-xiaohui/weakkey/releases/latest"><img src="https://img.shields.io/github/v/release/luo-xiaohui/weakkey?color=e8892f&label=%E6%9C%80%E6%96%B0%E7%89%88%E6%9C%AC" alt="最新版本" /></a>
  <a href="https://github.com/luo-xiaohui/weakkey/actions/workflows/ci.yml"><img src="https://img.shields.io/github/actions/workflow/status/luo-xiaohui/weakkey/ci.yml?branch=main&label=CI" alt="CI 状态" /></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-2f9e5b" alt="MIT 许可" /></a>
</p>

![双拼练习：键盘上标着当前方案的声母和韵母，高亮的字母是这一组重点练的键。](docs/screenshots/shuangpin-zh.png)

测速网站能告诉你一分钟打多少字，却不会告诉你是哪几个键在拖后腿。WeakKey 记录每一次按键的快慢和对错，算出最费时间的键和组合，下一组就多出含有它们的真实词语。

支持英文、全拼、双拼和编程符号。免费，可以离线用，不用注册。

## 怎么用

1. **先打三组。** 内容是普通词语，用来了解你的打字习惯。
2. **看看时间花在哪。** 每个键都和指法相近的键比快慢，再按它出现的多少折算。结果是一个好懂的数字，比如“`y` 每千词多花 2.7 秒”。
3. **用真实词语练。** 英文练习里约八成的词针对你的弱键，其余随机抽取，用来看你是整体变快了，还是只会打练过的词。重点出现得多密，可以自己选。
4. **练好就换。** 内置英文词库看最近的速度和准确率判断是否练好。其他练习达标后，还要换一批没练过的内容检验，之后隔几天抽查。一直没进步的先歇几组，免得死磕。

![弱点图：越靠右越慢，越靠上越容易打错。](docs/screenshots/weakness-zh.png)

具体算法见[算法说明](docs/ALGORITHM.md)（英文）。

## 能练什么

| | 练习内容 | 找哪些问题 |
| :-- | :-- | :-- |
| **全拼** | 3000 个常用词 | 慢的声母、韵母和音节，以及平翘舌、前后鼻音、`n`/`l`、`f`/`h` 混淆 |
| **双拼** | 同一批词，支持小鹤、自然码、微软、搜狗、智能 ABC | 方案里每个键熟不熟；键盘上的提示会随着熟练逐渐淡出 |
| **英文** | 3300 个常用词，另有前后缀和词根练习 | 慢的字母和字母组合 |
| **字母组** | 4～5 个字母一串，随机排列或按英文常见的顺序 | 26 个键里哪些还不熟 |
| **编程** | C/C++、Python、JavaScript/TypeScript、Java 代码片段，另有符号专练 | 慢的符号、漏按 Shift、括号配错、用同一只手按 Shift |
| **自己的词库** | 从 Anki、Qwerty Learner、CSV 或纯文本导入，也可以直接粘贴 Excel 里的列 | 同样的分析；可以设为单独统计，不影响平时的数据 |
| **任意文章** | 粘贴一段文字 | 只练习，不计入弱点 |

练中文时，请把输入法切到英文，直接打拼音字母，不用选字。

| 英文：多数词带着你的弱键 | 编程：提示该用哪只手按 Shift |
| :-: | :-: |
| ![英文练习](docs/screenshots/practice-zh.png) | ![编程练习](docs/screenshots/code-zh.png) |

另外还有 60 秒测试、领跑光标、速度趋势、错误类型分析和逐键回放。键盘布局支持 QWERTY、Colemak、Colemak-DH 和 Dvorak，界面有中英文和深浅色。

还没有记录时想先看看统计页，可以点**数据 → 体验示例数据**。

## 安装

**网页版**：[打开网页](https://luo-xiaohui.github.io/weakkey/)就能开始。想离线用，到 [Releases](https://github.com/luo-xiaohui/weakkey/releases/latest) 下载 `web-offline.html` 文件，双击打开。需要实体键盘。

**macOS 13.3 及以上（Apple 芯片）**：到 [Releases](https://github.com/luo-xiaohui/weakkey/releases/latest) 下载 `.dmg`，把 WeakKey 拖进“应用程序”。应用没有经过 Apple 公证，第一次打开会被拦下。先打开一次，关掉提示，再到**系统设置 → 隐私与安全性**里点**仍要打开**。

**Windows 10 / 11（x64）**：到 [Releases](https://github.com/luo-xiaohui/weakkey/releases/latest) 下载 `.zip`，解压整个文件夹，运行 `WeakKey.exe`。应用没有签名，如果弹出 SmartScreen，点**更多信息 → 仍要运行**。

每个版本都附有 `SHA256SUMS.txt`，可以用来核对下载的文件。Intel 芯片的 Mac 请用网页版；Linux 可以用网页版，也可以[自己编译桌面版](#从源码构建)。

## 你的数据

WeakKey 自己不发任何网络请求，没有数据上报，也不检查更新。

| 版本 | 练习记录存在哪 |
| :-- | :-- |
| 网页版 | 浏览器为这个网站保存的数据 |
| macOS | `~/Library/Application Support/WeakKey/WeakKey/weakkey.sqlite3` |
| Windows | `%LOCALAPPDATA%\WeakKey\WeakKey\weakkey.sqlite3` |

**在浏览器里清除网站数据，会把网页版的练习记录一起删掉，建议隔一段时间导出一次备份。** 三个版本的备份文件通用，换设备、换版本也靠它。每次按键的明细还能导出成 CSV。详见[隐私说明](PRIVACY.md)和[备份格式](docs/backup-format.md)（均为英文）。

## 从源码构建

<details>
<summary>环境要求和命令</summary>

需要 CMake 3.21 以上和支持 C++20 的编译器（Apple Clang 15、GCC 12 或 MSVC 2022）。桌面版还需要 Qt 6 Widgets。网页版只需要 Node.js 22。

**网页版**

```bash
node scripts/build-web.mjs
node web/tests/parity.test.mjs
node web/tests/flows.test.mjs   # 会启动本机的 Chrome
```

**macOS**

```bash
brew install cmake qtbase
cmake --preset macos-arm64-release
cmake --build --preset macos-arm64-release -j
ctest --preset macos-arm64-release
open build/macos-arm64-release/WeakKey.app
```

打包 `.dmg` 用 `./scripts/build-macos.sh`。

**Windows**

```powershell
.\scripts\build-windows.ps1 -QtRoot "C:\Qt\6.8.3\msvc2022_64"
```

**Linux**

```bash
cmake -B build/linux-release -DCMAKE_BUILD_TYPE=Release
cmake --build build/linux-release -j
ctest --test-dir build/linux-release --output-on-failure
```

**只跑核心测试，不装 Qt**

```bash
cmake --preset headless-test
cmake --build --preset headless-test -j
ctest --preset headless-test
```

</details>

## 更多

- [更新日志](CHANGELOG.md)
- [算法说明](docs/ALGORITHM.md)（英文）
- [代码架构](docs/ARCHITECTURE.md)（英文）
- [词库来源](docs/data-sources.md)（英文）
- [参与贡献](CONTRIBUTING.md)（英文）

遇到问题或有想法，欢迎[提 issue](https://github.com/luo-xiaohui/weakkey/issues)。

## 许可

WeakKey 使用 [MIT 许可](LICENSE)。桌面版动态链接未经修改的 Qt 6（LGPL-3.0），并包含公有领域的 SQLite；Windows 版另附微软 C++ 运行库。完整声明和替换 Qt 库的方法见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。

感谢 [Monkeytype](https://github.com/monkeytypegame/monkeytype)、[Keybr](https://www.keybr.com/) 和 [Ngram Type](https://github.com/ranelpadon/ngram-type) 带来的启发。

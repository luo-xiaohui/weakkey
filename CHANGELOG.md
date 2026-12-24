# Changelog

The release workflow publishes the section that matches `VERSION`.

## 3.2.0

Two new ways to practise, a better way to find weak keys on every track, and one weakness page for all of them. Existing history, settings and backups carry over. 本版新增字母组和词缀词根两种练习，改进了每种练习找弱点的方法，并把弱点页统一成一套。原有记录、设置和备份都可继续使用。

### Added

- **Focus strength.** Standard, Strong or Max decides how densely rounds are packed with your focus. The generator now prefers words where the focus letters are dense, instead of any word that contains one. The default is Strong. 新增“重点强度”：标准、加强、专攻。出题会优先选重点字母更密的词，默认为“加强”。
- **Letter groups, a mode of its own.** Groups of 4–5 letters train single keys. Random deals all 26 keys in turn, and Natural follows common English letter sequences. Its statistics are separate from English. 新增独立的“字母组”模式：每串 4～5 个字母，专练单个键，可选“随机”或“自然”，统计与英文分开。
- **Affixes and roots for English.** Each round takes three or four affixes, first alone, then in words, then mixed. Rounds are stored but stay out of the weak-key model. 英文新增“词缀词根”练习：先单独打，再放进单词，最后混合；成绩会保存，但不计入弱点模型。

### Changed

- **One weakness page for every kind of practice.** English now has the same bar of current focus, chart and eight columns as the others. Counts no longer cover a neighbour's letter, and a few milliseconds no longer fill the whole chart. 所有练习共用一个弱点页：英文也用同样的重点条、弱点图和 8 列表格；弱点图上的计数不再盖住旁边的字母，几毫秒的差别也不会被放大到占满整张图。
- **Plain names for the state of a focus.** Practicing, Resting, To check, To review, Mastered and Practiced, each with an explanation on hover. 重点状态改成六个直白的名字：练习中、休息中、待检验、待复习、已练好、曾练过，鼠标停上去有解释。
- **The result of calibration is one line** above the usual results, with the first keys to practise. 校准结果并入结果页顶部的一行，直接列出先练哪几个。
- The Chinese pacer is shown in characters per minute, like your speed. 中文领跑也用“字/分”显示。
- Results name the main kind of mistake only when there are at least three, and Chinese results no longer repeat the same numbers. 结果页错够 3 处才归纳主要错误；中文结果页不再重复同一组数字。
- Both editions use the same words for practice modes and columns, such as “extra per 1,000 words”. 两端的练习模式和列名叫法一致，例如统一写“每千词多花”。
- **Every track now finds weak keys by its own rules.** Chinese initials are no longer blamed for the pause before a word, and symbols that need Shift are compared with each other instead of with letters. Letter groups treat all 26 keys equally. Practising a unit no longer pushes it up the ranking. 每种练习改用适合自己的弱点算法：全拼不再把词首想拼音的时间算成声母慢，编程里要按 Shift 的符号只跟同类比，字母组的 26 个键同等对待，练得多也不会让排名变高。
- **Weak spots can be mastered.** A key passes on its recent practice across rounds, then on held-out words. One slip no longer resets it. 弱点能练好了：看最近多组的整体表现，再用没练过的词验收，偶尔手滑不会前功尽弃。
- Natural letter groups train rare keys such as `q` and `j` as often as common ones. 字母组的“自然”也能充分练到 `q`、`j` 这类冷门键。
- The first three rounds of every track only measure, and random words are spread over the round instead of coming first. 每种练习的前 3 组只摸底；随机内容分散在整组里，不再集中在开头。

### Fixed

- **Weak keys belong to a keyboard layout.** After a switch from QWERTY to Dvorak, English calibrates again and no longer suggests keys that were slow on the old layout. 弱点按键盘布局分开：换布局后英文会重新校准，不再推荐旧布局上的慢键。
- **Settings take effect at the right time.** Pins, focus strength and the pacer reach a round that has not started, leave a drill alone, and never touch another track. Each track also keeps its own accuracy target and its own pasted text. 设置在该生效时生效：固定重点、重点强度和领跑会作用到还没开始的那一组，不会冲掉短训，也不会影响别的练习；准确率目标和粘贴的文本按练习分开保存。
- Short English rounds keep at least six random words, so progress can always be measured, and Max packs clearly more letter pairs than Strong. 英文短组至少保留 6 个随机词，不会再看不到进步数据；练字母组合时，“专攻”比“加强”明显更密。
- "Why these" after calibration opens the list that holds the suggested keys, in the right word list. 校准后点“为什么是它们”，会直接打开推荐内容所在的那一页和词库。
- A replay on the desktop names the kind of practice it came from, and the trend chart shows a Chinese pacer in characters per minute. 桌面版历史回放写对了练习名称，趋势图里的中文领跑用“字/分”。
- The checkbox above the weakness table is visible on the desktop. 桌面版弱点表上方的勾选框不再看不见。
- The display menu of the Web edition shows the current automatic pace instead of an old one. 网页版“显示”菜单里的自动领跑速度不再是旧值。
- An isolated English deck shows its own weak keys in the statistics and in the details of a key. 独立统计的英文词库现在能看到自己的弱点，单个键的详情也用它自己的数据。
- With several kinds of practice in the history, the desktop overview no longer runs off a narrow window. 桌面版练过多种内容后，窄窗口里的总览页右侧不再被切掉。
- The details of an English letter show how long it takes as the first key of a word. 英文字母的详情里能看到它在词首的耗时。
- The automatic pacer rises by 1 WPM after four rounds at the accuracy target. It used to wait for 1% above it. 自动领跑：连续 4 组达标就提高 1 WPM，不再要求超出目标 1%。
- A restored backup no longer opens a track in custom-text mode without a text. 恢复备份后，不会再停在没有内容的“自定义文本”。
- A 60-second test with fewer than 10 characters leaves nothing behind. 不足 10 字的 60 秒测试不会留下痕迹。
- Opening or closing a keystroke replay on the desktop no longer makes the page jump. 桌面版打开或收起逐键回放时，页面不再先往上闪一下。
- An open keystroke replay fits on the result page without scrolling or an empty box. 展开逐键回放后整页不再需要滚动，也没有大片空白。
- The macOS icon matches the size of other apps in the Dock. macOS 图标大小与其他应用一致。

## 3.1.1

A small fix for people who switch input sources with Caps Lock. Existing history, settings and backups carry over. 修复用 Caps Lock 切换中英文时的提示闪现，原有记录、设置和备份都可继续使用。

### Fixed

- **Switching input source with Caps Lock no longer flashes a warning.** The Caps Lock warning now appears only when the lock blocks a letter or space, which is still not counted as a mistake. 用 Caps Lock 切换中英文时，不再闪现大写锁定提示；只有大写锁定真的挡住字母或空格时才提示，被挡住的按键仍不算打错。

## 3.1.0

This release brings the Web edition up to the desktop app: track-specific results, a readable weakness map and the same wording. Existing history, settings and backups carry over. 本版让网页版的结果页、弱点图和用词与桌面版看齐，原有记录、设置和备份都可继续使用。

### Added

- **Web results fit the track you practise.** Chinese rounds list the slowest syllables, missed words and common slips. Code rounds list the slowest symbols, Shift and brackets, and common slips. 网页版结果页按练习类型显示：中文看最慢音节、本组错词和常错键，编程看最慢符号、Shift 与括号和常错键。
- Progress shows the values before and after, such as `64 → 74 WPM`. 进步对比显示前后数值。
- Touch devices without a keyboard are told that practice needs one. 触屏设备会提示练习需要实体键盘。

### Changed

- **The Web weakness map is readable.** Close points merge into one with a count, axes use round numbers, and error rates stop at 100%. 网页版弱点图把挨得太近的点合并计数，坐标用整数刻度，出错率不超过 100%。
- **Chinese and code rounds start faster on the Web.** With 600 past rounds, the next one is ready in about 10 ms instead of 120 ms. 网页版历史较多时，中文和编程换组更快。
- Web and desktop now use the same names for the same numbers. 两端对同一项数据使用相同名称。
- Shuangpin finals read `Final ang (H)` instead of two bare names. 双拼韵母改为“韵母 ang (H)”的写法。
- On the Web, drill buttons on code rounds count lines, not words. 网页版编程的错误短训按“行”计数。

### Fixed

- The first-weak-keys card shows with the round that ends calibration, then goes away. Each scheme calibrates once, as on the desktop. 首次弱点卡片只在校准完成的那一组显示；与桌面版一致，每个方案各校准一次。
- The Enter key is named in error tables instead of blank. 错误表格会写明回车键，不再是空白。
- The phone layout shows the whole on-screen keyboard, and the records table scrolls instead of cutting off dates. 手机上能看到完整键盘；记录表过窄时可横向滚动。
- Shared links show a preview image, and the installed Web app uses the real icon. 分享链接有预览图，安装到桌面后显示正式图标。

## 3.0.1

This release fixes misleading statistics, backups that could not be written, and repetitive practice text. Existing history, settings and backups carry over. 本版修复统计显示错误、大量记录无法备份、练习内容重复等问题，原有记录、设置和备份都可继续使用。

### Fixed

- **Web statistics no longer drop to zero.** Practising English after another track made that track show 0 speed and 0% accuracy. The records were never lost. 练过英文后，中文或编程的统计不再显示为 0（记录本身没有丢失）。
- **Long histories can be backed up again.** Beyond 500,000 keystrokes the export failed. It now writes several files such as `-1of2`, which you select together to restore. 超过 50 万次按键后可以正常备份：自动分成多个文件，恢复时一次全选即可。
- **The Web v2-compatible backup can be imported.** Files exported by 3.0.0 were rejected and also contained settings. 网页版导出的 v2 兼容备份现在可以导入。
- **Restoring a backup brings back all preferences**, including pacer lock, highlighting, look-ahead and theme. 恢复备份时不再遗漏显示与领跑设置。
- **Code and custom English decks stop repeating themselves.** Neighbouring lines or words are never identical, and each appears at most twice per round when the deck is large enough. 编程练习和英文自定义词库不再连续出现相同内容。
- **The code speed trend keeps updating** after weak symbols are found. 找到弱点后，编程速度趋势会继续更新。
- **Resting weak keys are named** instead of "no weak keys". 弱键暂休时会说明是哪些键，不再提示"没有弱点"。
- The Chinese caret stays on the typed row at spaces (Web). 网页版中文光标在空格处不再跳行。
- A long pause no longer washes out the latency heatmap. 中途离开不再影响耗时热力图。
- Word lists saved as GBK or UTF-16 can be imported. 支持导入 GBK、UTF-16 编码的词库。
- Accented letters in custom text keep their base letter, so `café` becomes `cafe`. 自定义文本中的重音字母转为基本字母。
- Web warns when Caps Lock is on. Desktop no longer shows `+−6 ms`. 网页版增加大写锁定提示；桌面端修正 `+−` 显示。

### Changed

- Code rounds default to 120 characters, up from 40. A saved length of 40 is raised once. You can still choose 40 afterwards. 编程练习默认长度由 40 改为 120 字符；原来保存的 40 会调整一次，之后仍可改回。
- The Chinese and code 60-second tests draw new text every time, as English already did. 中文和编程的 60 秒测试改为每次随机抽题。
- Tab asks for a second press while a code round is running. 编程练习进行中，按两次 Tab 才会换组。
- Automatic focus no longer spends two slots on one key, such as key `h` and initial `h`. 自动重点不再重复占用同一个按键。

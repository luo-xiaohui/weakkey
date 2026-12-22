# Changelog

The release workflow publishes the section that matches `VERSION`.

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

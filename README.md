<p align="center">
  <img src="assets/atrium-256.png" alt="Atrium Glass" width="112">
</p>

<h1 align="center">Atrium Glass</h1>

<p align="center">
  <b>基于 Atrium Desktop 的 Windows 11 液态玻璃桌面（MIT fork）。</b><br>
  保留 Windows 的用法，换上实时折射的液态玻璃——任务栏、菜单栏、开始菜单、启动台、聚焦搜索、控制中心、通知和桌面小组件连成一个整体。
</p>

<p align="center">
  <a href="https://github.com/wudixgdawang112/atrium-glass/releases/latest"><b>下载</b></a>&nbsp;&nbsp;·&nbsp;&nbsp;<a href="#相比上游的改动"><b>改动</b></a>&nbsp;&nbsp;·&nbsp;&nbsp;<a href="#安装"><b>安装</b></a>&nbsp;&nbsp;·&nbsp;&nbsp;<a href="CHANGELOG.md"><b>更新日志</b></a>&nbsp;&nbsp;·&nbsp;&nbsp;<a href="docs/FAQ.md"><b>常见问题</b></a>&nbsp;&nbsp;·&nbsp;&nbsp;<a href="README_EN.md"><b>English</b></a>
</p>

<p align="center">
  <img src="https://img.shields.io/badge/version-4.0.1-3a3a3c?style=flat-square&labelColor=1d1d1f" alt="version 4.0.1">
  <img src="https://img.shields.io/badge/Windows-11-3a3a3c?style=flat-square&labelColor=1d1d1f" alt="Windows 11">
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-3a3a3c?style=flat-square&labelColor=1d1d1f" alt="MIT license"></a>
</p>

## 这是什么

Atrium Glass 是 [Atrium Desktop](https://github.com/wynter-yaxley/atrium-desktop) v3.3.0 的二次开发分支（fork），沿用它的 MIT 许可与设计语言，在 Windows 11 上提供一层实时折射的液态玻璃界面：悬浮任务栏、顶部菜单栏、开始菜单、启动台、聚焦搜索、文件堆栈、正在播放、状态圆环与控制中心、通知、桌面小组件和台前调度。

- **用法不变**：固定应用、切换窗口、右键菜单、把文件拖到图标上打开，都和 Windows 一样。
- **同一块玻璃**：栏、面板、菜单、通知和小组件共用一种材质，实时映出背后的桌面。
- **不注入系统进程、不改系统文件**；退出后 Windows 自己的任务栏照常回来。
- 完整的功能说明与设计规范仍以上游为准，见[上游文档与延伸阅读](#上游文档与延伸阅读)。

## 与上游的关系

- Fork 自 [`wynter-yaxley/atrium-desktop`](https://github.com/wynter-yaxley/atrium-desktop) **v3.3.0**。原项目版权归 `wynter-yaxley` 及 Atrium Desktop contributors 所有，依 [MIT 许可](LICENSE) 使用，在此向上游作者致谢。
- 本 fork 独立维护，版本号从 **v4.0.0** 起独立编号；产品显示名为 **Atrium Glass**，主程序为 `AtriumGlass.exe`。
- 为兼容既有配置与本地管道，设置中心 `Atrium.Settings.exe`、可选索引服务 `AtriumIndexer` 与数据目录 `%LOCALAPPDATA%\Atrium` 仍沿用上游名称。
- 相对上游的完整改动见 [CHANGELOG.md](CHANGELOG.md)。

## 相比上游的改动

以下为 Atrium Glass v4.0.0 相对上游 v3.3.0 的主要变化。

### 新增

- **第三种玻璃材质「透明玻璃」**：薄、锐利，零模糊、零色散，三种预设里最省性能。
- **独立「染色强度」滑块**：默认 0 时预设观感不变；调高时颜色更明显，不必再靠降低透明度来换。
- **系统快捷键接管**：`Win+S`、`Win+A`、`Win+X`、`Win+Tab` 改为打开 Atrium 自己的聚焦搜索、控制中心、快捷链接菜单和台前调度，不再弹出 Windows 对应界面。
- **其它窗口标题栏材质**：可为系统中其它应用的标题栏启用系统亚克力或云母材质（不注入进程，支持排除列表）。
- **游戏保护**：新增「记住识别到的游戏」开关（默认关闭）。
- **启动台导入桌面快捷方式**：可把桌面上的 `.lnk` / `.url` 快捷方式拖到任务栏启动台图标（追加到启动台）或拖到展开的启动台面板（按落点定位）；右键「导入桌面快捷方式」，支持「移到回收站」和「移到回收站并隐藏系统图标」两种方式，并可在通知卡片上撤销。
- **本地化**：为新增界面文案补充简体中文、土耳其语（tr）、俄语文案。
- **新名称与新图标**：产品更名为 Atrium Glass（主程序 `AtriumGlass.exe`）；应用图标重新绘制，A 字沿用上游几何与配色，底板为重新绘制的玻璃质感。

### 改进

- **游戏保护**：支持无边框全屏识别；前台切换改为事件驱动，暂停响应小于 40 ms；暂停期间释放显存；游戏运行时不吞全局热键。
- **托盘与通知**：交互与通知链路加固。

### 修复

- 修复色散在默认预设下不生效的问题。
- 修复启动台中协议 URL（如 `steam://`）条目无法启动的问题。
- 修复桌面开启「自动排列图标」时启动台条目的避让问题。
- 修复反复暂停 / 恢复游戏保护造成的约 15 MB 显存泄漏（含远程控制兼容模式）。
- 修复退出后系统任务栏自动隐藏状态残留的问题。
- 修复进入或退出全屏游戏（Atrium 暂停运行）时，台前调度收纳的后台窗口被全部还原铺到桌面的问题：暂停期间它们保持最小化，恢复后也不会再出现最小化过程，收纳分组与台上的窗口保持不变。

### 性能

- **空闲轮询退避**：约 62 次/秒 → 4 次/秒。
- **面板抓取裁剪**：面板备份帧与副屏抓取改为只拷贝面板区域，4K 拖动场景带宽减少约 94%。
- **显存优化**：专用显存占用 147.7 MB → 128.1 MB。

## 这个 fork 是怎么做出来的

Atrium Glass 的二次开发由**仓库维护者**提出需求、在真机上逐项验收并做最终取舍，具体实现由 AI Agent 完成：

- **Agent**：MiniMax Code 桌面端（MCode）主 Agent（路由名 `mavis`），并调度多个子任务分别完成代码改动、文档整理、图标绘制与验证。
- **模型**：`deepseek-flash`。
- **分工**：需求、体验判断与最终验证由维护者负责；代码修改、测试补齐、界面文案与文档整理、图标 SVG 绘制及图标资产导出由 MCode Agent 在维护者指导下完成。

所有改动都经过自动化测试和本机实测，但本 fork 不是上游官方版本，上游作者不为其背书；大部分改动由 AI 完成，仍可能存在未覆盖的问题，建议在了解风险后使用并自行备份重要数据。

**验证环境**：Windows 11 build 26300、2560×1440（125% 缩放）、HDR、RTX 5070 Ti 双显卡。原生单元测试 807 项通过（1 项按设计跳过），设置契约、本地化与 lint 检查通过；设置中心、启动台、通知、游戏保护与任务栏自动隐藏等改动经过真机鼠标与界面验证。尚未在其他 Windows 版本或硬件组合上完成全面测试。

**反馈**：问题与建议请到 [Issues](https://github.com/wudixgdawang112/atrium-glass/issues) 反馈（尽量附 Windows 版本和 `%LOCALAPPDATA%\Atrium\logs\core.log`）；安全问题请按 [SECURITY.md](SECURITY.md) 私下报告，不要公开细节。

## 安装

1. 到 [Releases](https://github.com/wudixgdawang112/atrium-glass/releases) 下载最新的 zip 发布包（文件名以 Release 页面实际附件为准），解压到任意普通文件夹。
2. 运行 `AtriumGlass.exe`。屏幕底部会出现玻璃任务栏，首次运行会导入 Windows 任务栏上固定的应用。
3. 双击托盘里的 Atrium Glass 图标，或右键选择「外观设置…」，打开设置中心；材质、尺寸、固定应用、通知、小组件和各模块开关都在这里。
4. 右键托盘图标选择退出即可完全退出。设置保存在 `%LOCALAPPDATA%\Atrium`。若曾开启聚焦搜索里可选的「增强搜索」，`AtriumIndexer` 服务可在设置中心关闭或在卸载时一并移除。

**系统要求**：Windows 11。显卡与驱动的具体要求沿用上游说明，见 [docs/FAQ.md](docs/FAQ.md)（如双显卡笔记本首次运行后需重启一次、远程控制/录屏兼容等）。

### 未签名与 SmartScreen 提示

发布包没有代码签名，新文件在 Windows 那里还没有信誉，首次运行可能被拦截：

- **SmartScreen 提示「Windows 已保护你的电脑」**：点「更多信息」→「仍要运行」。
- **提示「应用程序控制策略已阻止此文件」**：是智能应用控制或所在单位的应用控制策略拦下了新文件。可在 PowerShell 运行 `(Get-MpComputerStatus).SmartAppControlState` 查看：结果为 `On` 时，可在 Windows 安全中心 → 应用和浏览器控制 → 智能应用控制中关闭（注意：部分 Windows 版本关闭后不重装系统无法再打开）；结果为 `Off` 仍被拦截时，多半是单位策略，请联系管理员放行 Atrium Glass 所在目录。

## 注意事项与已知限制

- **字体**：受 MiSans 字体许可限制，源码仓库不含 MiSans 字体文件（不纳入 Git）；GitHub Release 的便携包内随附未经修改的三个 MiSans 字重（与上游做法一致，设置中心「关于」页已署名）。缺少字体时界面回退到 **Segoe UI Variable** 与系统中文字体。
- **第三方应用图标**：不含微信、QQ、飞书、Spotify 等第三方应用的商标图标（`assets/apps/*.png` 属各公司商标，源码仓库和 Release 便携包都不包含）；设置中心「通知来源 / 正在播放」列表里，已安装的应用从程序本身取图标，找不到程序时显示通用回退字形。
- **自动更新**：`autoUpdate` 默认关闭，避免从上游仓库拉取更新覆盖本 fork 的构建。开启后将从本仓库 `wudixgdawang112/atrium-glass` 的 Releases 检查更新；开启前请确认发布包来源并自行验证。
- **翻译**：新增的土耳其语（tr）与俄语（ru）文案尚未经母语者审校，欢迎反馈修正。
- **截图**：README 的界面预览为 Atrium Glass 4.0.0 实机截图；`docs/` 其余配图仍沿用上游文档原图。
- 其它已知限制（远程控制/录屏兼容、双显卡回退等）同 [docs/FAQ.md](docs/FAQ.md)。

### 界面预览

<p align="center">
  <img src="docs/images/readme/atrium-glass-desktop.jpg" alt="Atrium Glass 4.0.0：桌面与液态玻璃任务栏" width="100%">
</p>

<p align="center">
  <img src="docs/images/readme/atrium-glass-launchpad.jpg" alt="Atrium Glass 4.0.0：启动台" width="100%">
</p>

<sub>以上为 Atrium Glass 4.0.0 在 Windows 11（2560×1440，125% 缩放）下的实机截图；预览背景照片为随包内置的 assets/backgrounds 图片（Martin Martz，Unsplash License）。</sub>

## 上游文档与延伸阅读

`docs/` 下的文档沿用上游术语，文中「Atrium」指 Atrium Glass，`AtriumGlass.exe` 指 Atrium Glass 的主程序。

- **设计规范**：[docs/DESIGN.md](docs/DESIGN.md) · [docs/DESIGN_EN.md](docs/DESIGN_EN.md)
- **常见问题与自查清单**：[docs/FAQ.md](docs/FAQ.md) · [docs/FAQ_EN.md](docs/FAQ_EN.md)
- **控件库**：[docs/CONTROLS.md](docs/CONTROLS.md) · [docs/CONTROLS_EN.md](docs/CONTROLS_EN.md)
- **图标库**：[docs/ICONS.md](docs/ICONS.md) · [docs/ICONS_EN.md](docs/ICONS_EN.md)
- **托盘技术说明**：[docs/TRAY.md](docs/TRAY.md)
- **设置协议**：[docs/SETTINGS-PROTOCOL.md](docs/SETTINGS-PROTOCOL.md)
- **从上游旧版本迁移**：[docs/UPGRADE-MIGRATION.md](docs/UPGRADE-MIGRATION.md)
- **本 fork 更新日志**：[CHANGELOG.md](CHANGELOG.md)
- **上游仓库**：[wynter-yaxley/atrium-desktop](https://github.com/wynter-yaxley/atrium-desktop) — 完整功能说明、原始截图与发布历史。

## 构建

需要 .NET 10 SDK，以及带 C++ 工作负载和 Windows SDK 的 Visual Studio 或 Build Tools（CMake 3.25+）。

```powershell
./tools/build.ps1          # 打包时加 -Zip，输出目录见脚本说明
```

核心是 C++20（Win32、Direct3D 11、DirectComposition），设置中心是 WinUI 3。

## 致谢

- 上游 [Atrium Desktop](https://github.com/wynter-yaxley/atrium-desktop) 作者 `wynter-yaxley` 与所有 contributors：本项目的设计、核心实现与文档来自上游。
- 图标母版以 [Tabler Icons](https://tabler.io/icons)（MIT）为起点；预览背景图来自 Martin Martz（Unsplash License）；输入法字符轮廓取自 Noto Sans CJK SC（SIL OFL 1.1）。详见 [NOTICE](NOTICE)。

## 许可证

[MIT](LICENSE)。上游版权归 `wynter-yaxley` 与 Atrium Desktop contributors 所有，Atrium Glass 的修改部分版权归 Atrium Glass contributors 所有。视觉灵感来自 Apple 的 Liquid Glass；本项目与 Apple、Microsoft 无关。

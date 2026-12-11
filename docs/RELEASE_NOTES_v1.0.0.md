# EisbarTools v1.0.0

## 核心亮点与首发说明

EisbarTools v1.0.0 正式发布。本项目将多款高频桌面效率工具融合为单一轻量化 Windows 套件，采用按需开启、默认零热键抢占与原生低内存驻留架构。

### 全新功能与核心能力

- **全量品牌化与独立数据空间**：启用全新极简几何北极熊（Eisbär）品牌标识与高对比深浅色自适应托盘图标；配置与缓存独立存储于 `%LOCALAPPDATA%\EisbarTools`，与其它工具完全隔离。
- **桌面层多屏外设电量与性能卡片**：内置纯 Rust 零依赖外设电量引擎（支持鼠标/键盘/蓝牙/HID 无线外设），以半透明磨砂卡片优雅常驻桌面右上角（`HWND_BOTTOM` 永远沉于普通窗口之下，不遮挡工作区与游戏），支持多显示器右键切换、跨屏磁吸与性能指标融合显示。
- **完整老板键隐匿与窗口缩放（QuickHide）**：支持进程模式与窗口模式双视图、四列详情（软件名称/窗口标题/软件地址/大小%）、右键快捷添加/移出默认隐藏进程、单项隐藏/还原/缩放、同步隐藏任务栏按钮与隐藏时自动静音/暂停进程，并自动迁入既有 `quickHide.ini` 配置。
- **多屏显示拓扑调度与系统自动化**：集成 CCD 多屏快照一键切换、断网自动重连指定 Wi-Fi、提交内存异常检测取证与中键屏幕放大镜，以及截图/OCR/搜索/剪贴板/手势/窗口管理等 20+ 可按需启停的效率模块。
- **纯 GitHub Releases 可选式自动更新**：检查 `liu200833099/EisbarTools` 官方 Releases，零第三方遥测；发现新版本仅通过角标与横幅提醒，由用户自主决定是否下载并一键原地热更新。

## English Release Highlights

EisbarTools v1.0.0 is officially released as an all-in-one, on-demand Windows productivity suite with low idle footprint and zero default hotkey hijacking.

### New Features

- **Independent Brand & Isolated Data Directory**: Introduces the minimalist geometric polar bear (Eisbär) icon suite with adaptive dark/light taskbar contrast and isolated data storage under `%LOCALAPPDATA%\EisbarTools`.
- **Multi-Monitor Desktop Battery & Performance Widget**: Built-in Rust peripheral battery engine displayed as a frosted glass top-right desktop widget (`HWND_BOTTOM`, never covering active apps or games) with multi-monitor switching, snap-to-corner dragging, and optional CPU/RAM metrics.
- **Full Boss-Key Window & Process Cloaking (QuickHide)**: Process & window dual-mode table, right-click quick add/remove default hidden processes, per-item hide/restore/scale, mute/suspend on hide, and automatic migration from existing `quickHide.ini`.
- **Display Topology Automation & Modular Suite**: Includes CCD multi-display snapshots, Wi-Fi auto-reconnect, commit-memory anomaly inspection, middle-click magnifier, plus 20+ toggleable modules all off by default until enabled.
- **User-Controlled GitHub Releases Updater**: Queries `liu200833099/EisbarTools` Releases directly with zero third-party telemetry; notifies only when a new release is available so users choose when to download and update.

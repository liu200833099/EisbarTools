# EisbarTools

**EisbarTools** 是一款面向 Windows 10/11 的轻量化一体化效率工具套件，采用**全部功能按需开启、默认零热键抢占、低资源驻留**设计，将无线外设电量监控、老板键隐匿缩放、多屏显示拓扑调度与 20+ 桌面效率模块整合进单一可执行程序。

## 核心特性

- **按需低占用架构**：冷启动默认全部模块关闭、零默认快捷键抢占，用户开启哪个模块才启动对应线程/钩子；系统托盘常驻 Eisbar「E + 扳手」品牌图标，与助手、TV 沿用统一字标。
- **桌面层多屏外设电量与性能卡片**：内置纯 Rust 零依赖外设电量引擎（支持蓝牙/HID 无线鼠标、键盘等设备），以半透明磨砂卡片常驻桌面右上角（`HWND_BOTTOM` 永远沉于普通应用与游戏窗口之下，不遮挡工作区），支持多显示器切换、跨屏拖拽磁吸与可选 CPU/内存指标融合显示。
- **老板键隐匿与窗口缩放（QuickHide）**：支持进程模式 / 窗口模式双视图、四列详情（软件名称 / 窗口标题 / 软件地址 / 大小%）、右键快捷添加到/移出默认隐藏进程、单项隐藏/还原/缩放、同步隐藏任务栏按钮、隐藏自动静音与挂起进程，并兼容既有 `quickHide.ini` 无损迁移。
- **多屏 CCD 调度与系统自动化**：支持多屏显示拓扑快照（`.dsc`）按星期/时间自动切换、断网自动重连指定 Wi-Fi、提交内存异常监测取证与中键屏幕放大镜。
- **桌面宠物与键鼠音效**：在「功能模块」里可分别开启桌面宠物、鼠标音效和键盘音效。拖动北极熊可调整位置，缩放范围为 50%–200%；鼠标点击和键盘敲击音量分别可调（0%–100%）。三个模块只接收动作类型，不记录键名或输入内容。桌宠交互参考 [Clack Clack](https://github.com/chingyim/clack-clack)，图形自行绘制，音效在本地合成。
- **内置全套桌面效率模块**：按需开启截图与贴图、离线高精度 OCR、极速文件搜索、剪贴板历史与粘贴队列、鼠标手势、窗口分屏与工作区、按键显示、聚光灯、文件占用解锁等模块。
- **零遥测、用户自主可控更新**：纯直连 `liu200833099/EisbarTools` GitHub Releases 检查更新，无任何第三方服务器或匿名遥测；发现新版本仅通过角标与横幅提醒，由用户自主点击下载（带 SHA-256 校验）并一键原地热更新。

## 目录结构

```text
EisbarTools/
├── src/                  # C++20 宿主、核心引擎、OmniSuite 与 Rust 外设电量内核
├── ui/                   # React + TypeScript + Vite 前端设置界面与 16 语种词典
├── resources/            # Eisbar「E + 扳手」品牌 ICO 图标套件、电池托盘资源与内嵌 DLL
├── i18n/                 # 原生 Win32 界面多语种词典
├── docs/                 # 版本更新日志 (RELEASE_NOTES_vX.Y.Z.md)
├── scripts/              # 工程构建与质量辅助脚本
├── packaging/            # 安装包与打包清单配置
├── tests/                # C++ / 前端自动化测试套件
├── VERSION               # 单一版本号事实源 (SemVer)
├── CMakeLists.txt        # CMake 构建配置
├── deploy.ps1            # 本地编译、门禁校验与部署脚本 (产出 deploy_dist/)
├── release.ps1           # 一键版本升级、便携包打包、SHA-256 生成与 GitHub 发布脚本
└── .github/workflows/    # GitHub Actions 推送 Tag 自动构建发布工作流
```

## 快速构建

> 环境依赖：Visual Studio 2022+ (MSVC C++20)、CMake 3.25+、Node.js 20+、Rust Toolchain (`x86_64-pc-windows-msvc`)、PowerShell 7 (`pwsh`)。

```powershell
# 1. 安装前端依赖并编译校验
cd ui
npm install
npm run build
cd ..

# 2. 编译 C++ / Rust 原生模块并部署到 deploy_dist/EisbarTools.exe
pwsh -NoProfile -File .\deploy.ps1 -SkipUI -SkipTests -SkipInstaller
```

## 发版与自动更新流程

本项目提供两种发版方式，发布完成后用户端在「关于」页或下次检查更新时即可收到提示并自主选择是否升级：

### 方式一：本地一键发版（推荐）

```powershell
# 仅本地构建并生成 releases/v1.0.1/ 便携包与 SHA256SUMS.txt
pwsh -NoProfile -File .\release.ps1 -Version 1.0.1 -Notes "优化多屏外设电量卡片与老板键交互"

# 构建打包并直接创建 Tag 发布到 GitHub Releases（需提前 gh auth login 或设置 $env:GITHUB_TOKEN）
pwsh -NoProfile -File .\release.ps1 -Version 1.0.1 -Notes "优化多屏外设电量卡片与老板键交互" -PublishGitHub
```

### 方式二：推送 Git Tag 触发 GitHub Actions 自动构建发布

```powershell
# 更新 VERSION 与 docs/RELEASE_NOTES_v1.0.1.md 后提交并推送标签
git tag -a v1.0.1 -m "Release v1.0.1"
git push origin main --tags
```

## 开源协议与上游致谢

本项目基于 **GNU General Public License v3.0 (GPL-3.0)** 开源，详见 [LICENSE](LICENSE) 与 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。

衷心致谢以下优秀开源项目提供的架构与灵感基础：
- [Tools3000](https://github.com/yuan278501381/Tools3000)（GPL-3.0）
- [BatteryHub](https://github.com/Aetopia/BatteryHub) / 无线外设电量查询实现
- quickHide 老板键窗口隐匿与缩放理念

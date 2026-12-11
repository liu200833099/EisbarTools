#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <windows.h>

namespace omnitool::quickhide {

/// QuickHide 老板键配置（完整对齐原版 quickHide 全部精髓）
struct QuickHideConfig {
    bool enabled = false;
    std::string list_mode = "process";            // "process"（进程模式）| "window"（窗口模式）
    bool show_background_procs = false;           // 进程模式同时列出后台/托盘进程
    std::vector<std::string> processes;           // 默认隐藏进程名（小写无 .exe）
    std::vector<std::string> process_keywords;    // 关键词模糊匹配
    std::vector<std::string> process_exclusions;  // 排除进程名（优先于默认与关键词）
    std::vector<std::string> extra_classes = {"dnf_wnd_chat"}; // 额外跨进程窗口类名
    std::unordered_map<std::string, int> scale_percent;        // 进程名 -> 25..100
    std::string hide_hotkey;
    std::string show_hotkey;
    std::string scale_hotkey;
    int watch_interval_ms = 500;
    bool restore_on_exit = true;
    bool mute_on_hide = false;
    bool suspend_on_hide = false;
    bool hide_taskbar_when_scaled = false;        // 缩放窗口时同步隐藏任务栏按钮
};

/// 被隐藏的窗口身份记录（PID + 进程创建时间 + 类名三重校验，防止系统复用句柄误伤）
struct HiddenWindowEntry {
    HWND hwnd = nullptr;
    uint32_t pid = 0;
    uint64_t process_start_ticks = 0;
    std::string class_name;
    std::string proc_name;
    std::string title;
    WINDOWPLACEMENT placement = {};
    RECT base_rect = {};
};

/// 缩放基准状态（进程名|窗口类 -> 基准尺寸 + 上次应用尺寸，防止反复缩放越缩越小）
struct ScaleTargetState {
    RECT base_rect = {};
    RECT applied_rect = {};
    bool has_applied = false;
};

/// 运行中进程信息（进程模式四列列表：软件名称、窗口标题、软件地址、大小%）
struct RunningProcessItem {
    std::string norm_name;
    std::string display_name;
    std::string window_title;
    std::string exe_path;
    uint32_t window_count = 0;
    int scale_percent = 100;
    bool is_default = false;
    bool matched_by_keyword = false;
    bool hidden = false;
    bool checked = false;
};

/// 运行中独立窗口信息（窗口模式四列列表：每个窗口独立 HWND 勾选与隐匿）
struct RunningWindowItem {
    uintptr_t hwnd = 0;
    uint32_t pid = 0;
    std::string norm_name;
    std::string display_name;
    std::string window_title;
    std::string exe_path;
    int scale_percent = 100;
    bool is_default_process = false;
    bool hidden = false;
    bool checked = false;
};

/// QuickHide 老板键隐匿 + 静音/暂停 + 等比缩小核心引擎（纯 Win32/WASAPI）
class QuickHideEngine {
public:
    explicit QuickHideEngine(std::wstring dataDir);
    ~QuickHideEngine();

    void updateConfig(const QuickHideConfig& cfg);
    QuickHideConfig config() const;

    /// 按当前模式（进程模式 / 窗口模式）一键隐藏目标窗口（并按配置静音或暂停）
    int hideTargets();

    /// 一键全部还原（恢复原位置/大小/层级 + 恢复静音/解挂进程 + 恢复缩放隐藏的任务栏按钮）
    int restoreAll();

    /// 按当前模式对目标执行等比缩放（25%~100% 挂机模式，基于基准尺寸不累积缩小）
    int applyScaleToTargets();

    /// 右键快捷动作：单进程 / 单窗口即时隐藏、还原、缩放
    int hideSingleWindow(HWND hwnd);
    int restoreSingleWindow(HWND hwnd);
    int scaleSingleWindow(HWND hwnd, int pct);
    int hideSingleProcess(const std::string& normProc);
    int restoreSingleProcess(const std::string& normProc);
    int scaleSingleProcess(const std::string& normProc, int pct);

    /// 窗口模式勾选状态维护（记录手动勾选与 opt-out，不随列表刷新丢失）
    void setWindowChecked(HWND hwnd, bool checked);
    void clearWindowSelections();

    /// 监视器补藏心跳（仅在进程模式隐藏会话进行中每 500ms 补藏新弹出的窗口）
    int watchTick();

    /// 枚举当前运行列表（进程模式 / 窗口模式）
    std::vector<RunningProcessItem> listRunningProcesses() const;
    std::vector<RunningWindowItem> listRunningWindows() const;

    bool isHiddenActive() const;
    size_t hiddenCount() const;

    static std::string normalizeProcName(const std::string& raw);
    static bool queryProcessStartTicks(uint32_t pid, uint64_t& outTicks);

private:
    bool matchesProcessUnlocked(const std::string& normProc) const;
    bool matchesDefaultExactUnlocked(const std::string& normProc) const;
    bool matchesKeywordUnlocked(const std::string& normProc) const;
    bool isWindowCheckedUnlocked(HWND hwnd, const std::string& normProc) const;
    bool matchesExtraClassUnlocked(const std::string& classLower) const;
    bool matchesWindowIdentity(const HiddenWindowEntry& entry) const;
    bool hideOneHwndUnlocked(HWND hwnd, std::unordered_set<uint32_t>& outPids);
    bool scaleOneHwndUnlocked(HWND hwnd, const std::string& proc, int pct);
    void applyTaskbarHiddenForScaledUnlocked(HWND hwnd, bool hideFromTaskbar);
    void restoreAllScaledTaskbarButtonsUnlocked();
    RECT resolveBaseRectUnlocked(const std::string& key, const RECT& current);
    void rememberBaseAndAppliedUnlocked(const std::string& key, const RECT& base, const RECT& applied);
    void saveStateFileUnlocked();
    void loadAndRecoverStateFile();
    void saveScaleBaseFileUnlocked();
    void loadScaleBaseFile();

    void muteProcessesUnlocked(const std::unordered_set<uint32_t>& pids);
    void unmuteAllUnlocked();
    void suspendProcessesUnlocked(const std::unordered_set<uint32_t>& pids);
    void resumeAllSuspendedUnlocked();

    mutable std::mutex mu_;
    std::wstring data_dir_;
    QuickHideConfig cfg_;
    bool session_active_ = false;
    std::vector<HiddenWindowEntry> hidden_;
    std::unordered_set<uintptr_t> hidden_hwnds_;
    std::unordered_set<uintptr_t> window_manual_checked_;
    std::unordered_set<uintptr_t> window_opted_out_;
    std::unordered_map<uintptr_t, LONG_PTR> scaled_taskbar_orig_exstyle_;
    std::unordered_map<std::string, ScaleTargetState> scale_targets_;
    std::unordered_map<std::wstring, bool> saved_mute_states_;
    std::vector<std::pair<uint32_t, uint64_t>> suspended_pids_;
};

} // namespace omnitool::quickhide

#pragma once

#include <functional>
#include <string>
#include <vector>
#include <windows.h>

namespace omnitool::perf {

/// 桌面卡片外设电量条目
struct TaskbarBatteryPill {
    std::string id;
    std::string name;
    std::string device_type; // mouse / keyboard / headset / controller / laptop / battery
    int capacity = -1;       // 0~100，-1 表示在线但未上报
    bool estimated = false;
    bool charging = false;
};

/// EisbarTools 桌面右上角融合状态小组件（外设电量 + 可选性能监测）：
/// - 始终置于桌面之上、所有普通应用窗口之下（HWND_BOTTOM，非 TOPMOST），绝不影响或遮挡任何软件/游戏；
/// - 32bpp 预乘 Alpha 圆角磨砂玻璃卡片 + Per-Monitor DPI 感知；
/// - 完整多显示器兼容：默认吸附在指定显示器工作区（rcWork）右上角，支持右键切换目标显示器、跨屏拖动磁吸、多屏 CCD 切换自动重定位；
/// - WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW 永不抢夺焦点。
class TaskbarPerfBar {
public:
    struct Config {
        bool show_perf = false;          // 是否在桌面卡片中显示内存/CPU 性能区
        bool show_battery_pills = false; // 是否在桌面卡片中显示外设电量区
        bool locked = false;
        /// 吸附模式："topRight"（目标显示器右上角，默认）| "custom"（手动拖动位置）
        std::string dock_mode = "topRight";
        int monitor_index = 0;           // 0 = 主显示器，1/2... = 对应物理显示器序号
        int x = -1;
        int y = -1;
    };

    struct Callbacks {
        std::function<void()> onClickPerf;
        std::function<void(POINT anchor)> onClickBattery;
        std::function<void(const std::string& dockMode, int monitorIndex, int x, int y)> onLayoutChanged;
        std::function<void(bool locked)> onLockToggled;
        std::function<void()> onRefreshBattery;
        std::function<void()> onHideRequested;
    };

    TaskbarPerfBar();
    ~TaskbarPerfBar();

    bool create(const Config& cfg, Callbacks callbacks);
    void destroy();

    void updateConfig(const Config& cfg);
    void updateMetrics(double physMemPct, double commitPct, double cpuPct,
                       uint64_t physUsedMb = 0, uint64_t physTotalMb = 0,
                       uint64_t commitUsedMb = 0, uint64_t commitLimitMb = 0,
                       uint32_t processCount = 0);
    void updateBatteries(const std::vector<TaskbarBatteryPill>& pills);

    /// 供宿主在收到 WM_DISPLAYCHANGE / CCD 切屏后调用，立即按最新显示器布局重算位置
    void onDisplayChanged();

    HWND hwnd() const { return hwnd_; }

private:
    struct MonitorSnap {
        HMONITOR hmon = nullptr;
        RECT work = {};
        RECT full = {};
        bool is_primary = false;
        UINT dpi = 96;
        int index = 0;
    };

    static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static std::vector<MonitorSnap> enumerateMonitors();
    bool shouldBeVisible() const;
    void repositionAndRender(bool forceRepaint = false);
    bool queryLightMode() const;
    size_t visibleBatteryCount(int availableHeightPx) const;
    SIZE computeDesiredSize(int availableHeightPx) const;
    void renderLayered();
    void updateTooltipText();
    void showContextMenu(POINT screenPt);
    void clampToNearestWorkArea(int& x, int& y, int w, int h, int* outMonIdx = nullptr) const;

    Config cfg_;
    Callbacks callbacks_;
    HWND hwnd_ = nullptr;
    HWND tooltip_hwnd_ = nullptr;
    bool light_mode_ = false;
    bool hovered_ = false;
    bool tracking_leave_ = false;
    float dpi_scale_ = 1.0f;
    float battery_section_bottom_px_ = 0.0f;

    double phys_pct_ = 0.0;
    double commit_pct_ = 0.0;
    double cpu_pct_ = 0.0;
    uint64_t phys_used_mb_ = 0;
    uint64_t phys_total_mb_ = 0;
    uint64_t commit_used_mb_ = 0;
    uint64_t commit_limit_mb_ = 0;
    uint32_t process_count_ = 0;
    std::vector<TaskbarBatteryPill> batteries_;

    bool dragging_ = false;
    bool moved_beyond_ = false;
    POINT drag_start_cursor_ = {};
    POINT drag_start_win_ = {};
};

} // namespace omnitool::perf

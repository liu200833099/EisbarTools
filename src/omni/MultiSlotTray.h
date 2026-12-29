#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>
#include <windows.h>

namespace omnitool::tray {

/// 托盘显示模式（对齐 BatteryHub src/main/tray.js）
enum class BatteryTrayMode {
    PerDevice = 0, // 每台在线外设在任务栏占一个独立图标
    List = 1,      // 合并到单一图标（悬停 Tooltip + 点击弹出 Flyout）
};

/// 单个外设在托盘上的渲染描述
struct TrayBatteryBadge {
    std::string device_id;
    std::string name;
    std::string device_type; // mouse / keyboard / headset / controller / camera / laptop / battery
    int capacity = -1;       // 0..100, -1=未知
    bool estimated = false;
    bool charging = false;
    bool offline = false;
};

/// BatteryHub 风格固定 GUID 多槽位任务栏图标管理器：
/// - slot 0..7 绑定固定不变的硬编码 GUID（NOTIFYICONDATAW.guidItem），
///   彻底解决 Win11 设备断线隐藏、重连再显示后图标缩回溢出区的问题；
/// - 监听 HKCU\...\Personalize\SystemUsesLightTheme 自动区分任务栏浅/深色主题反色；
/// - 优先从 assets/tray 或 assets/tray-light 加载预渲染图标，无图标文件时矢量自绘动态电池/设备图标；
/// - 原地更新严格走 NIM_MODIFY，零闪烁。
class MultiSlotTrayManager {
public:
    static constexpr size_t kMaxDeviceSlots = 8;

    MultiSlotTrayManager();
    ~MultiSlotTrayManager();

    bool initialize(
        HWND messageHwnd,
        UINT callbackMsg,
        std::wstring assetsRootDir,
        std::function<void(int slotIndex, const RECT& iconRect)> onLeftClick,
        std::function<void(int slotIndex, POINT cursor)> onRightClick);

    void shutdown();

    void setMode(BatteryTrayMode mode);
    void setEnabled(bool enabled);
    void setShowDeviceType(bool showType);

    /// 刷新在线外设列表并增量更新任务栏槽位图标
    void updateDevices(const std::vector<TrayBatteryBadge>& devices);

    /// 处理 WM_SETTINGCHANGE（任务栏浅/深色切换）与 TaskbarCreated（Explorer 重启恢复）
    void handleSettingChange();
    void handleTaskbarCreated();

    /// 处理托盘回调消息（返回 true 表示已消费）
    bool handleTrayCallback(WPARAM wp, LPARAM lp);

    /// 读取系统任务栏是否为浅色（SystemUsesLightTheme == 1）
    static bool queryIsLightTaskbar();

    /// 获取某个槽位的固定 GUID（供单测校验唯一性与确定性）
    static GUID slotGuid(size_t slotIndex);

private:
    struct SlotState {
        bool visible = false;
        std::string last_render_key;
        std::wstring last_tooltip;
        HICON current_icon = nullptr;
    };

    void rerenderAll();
    void hideSlot(size_t index);
    void showOrUpdateSlot(size_t index, const std::string& renderKey, const std::wstring& tooltip,
                          int capacity, bool charging, bool offline, const std::string& deviceType);
    HICON acquireIcon(const std::string& renderKey, int capacity, bool charging, bool offline, const std::string& deviceType);
    HICON renderDynamicBatteryIcon(int capacity, bool charging, bool offline, const std::string& deviceType, bool lightTaskbar);

    HWND msg_hwnd_ = nullptr;
    UINT callback_msg_ = 0;
    std::wstring assets_root_;
    BatteryTrayMode mode_ = BatteryTrayMode::PerDevice;
    bool enabled_ = true;
    bool show_type_ = true;
    bool light_taskbar_ = false;
    std::vector<TrayBatteryBadge> devices_;
    SlotState slots_[kMaxDeviceSlots];
    std::unordered_map<std::string, HICON> icon_cache_;
    std::function<void(int, const RECT&)> on_left_click_;
    std::function<void(int, POINT)> on_right_click_;
};

} // namespace omnitool::tray

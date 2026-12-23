#pragma once

#include <windows.h>
#include <atomic>
#include <chrono>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#include <nlohmann/json.hpp>

#include "omni/DesktopPet.h"
#include "omni/DisplayCcdEngine.h"
#include "omni/InputSounds.h"
#include "omni/MultiSlotTray.h"
#include "omni/NonActivatingConfirmDialog.h"
#include "omni/PerfSampler.h"
#include "omni/QuickHideEngine.h"
#include "omni/ScreenMagnifierEngine.h"
#include "omni/SystemAutoScheduler.h"
#include "omni/TaskbarPerfBar.h"
#include "omni/WifiFailoverEngine.h"

namespace tools3000::omni {

/// OmniTool 一体化融合中控器：
/// 统一协调 BatteryHub（外设电量 + 固定 GUID 多槽位托盘）、SystemAuto（多屏 CCD 调度 + 断网连 WiFi）、
/// PerfGuard（提交内存取证 + 任务栏贴面悬浮条）、QuickHide（老板键隐匿 + 静音/缩放）、中键放大镜、桌宠与键鼠音效。
/// 各模块遵循“关闭即零线程/零窗口/零钩子/零托盘占用”的按需运行契约。
class OmniSuiteHost {
public:
    static constexpr UINT WM_OMNI_BATTERY_TRAY = WM_APP + 215;

    static OmniSuiteHost& instance();

    /// 在宿主 ConfigManager::initialize 之后、加载任何插件之前调用：
    /// 写入冷启动“全功能默认关闭 + 零热键抢占”基线，并自动无损迁移用户现有的 quickHide.ini 与 MyTool 配置
    static void ensureColdStartAndMigrateOnce(const std::filesystem::path& dataDir);

    /// 从 %APPDATA%\quickHide\quickHide.ini（或工程同级 qh\quickHide.ini）导入用户现有 QuickHide 配置
    static bool importLegacyQuickHideIni(std::string* outSummary = nullptr);

    /// 在宿主 initializeSubsystems 末尾调用
    void initialize(HWND messageHwnd, HINSTANCE hInstance, const std::filesystem::path& dataDir);

    /// 在宿主 shutdownSubsystems 中调用
    void shutdown();

    /// 在主消息窗口 MessageWindowProc 中转发处理（返回 true 表示已消费）
    bool handleWindowMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT wmTaskbarCreated);

    /// 保留中键放大镜原有的手势暂停与全屏让位逻辑。
    void onLowLevelMouseEvent(WPARAM wp) noexcept;
    /// 复用宿主输入分发链，只接收事件类型，不接收键值。
    void onInputActivity(WPARAM message) noexcept;

    /// 在「功能模块」页实时热启停（无需重启）
    bool setModuleEnabled(const std::string& moduleId, bool enabled);
    bool isModuleEnabled(const std::string& moduleId) const;

    /// 返回各融合模块的 PluginStatus 风格 JSON（供功能模块页无缝并入总览）
    nlohmann::json buildBuiltinModuleStatuses() const;

    /// 返回给 BatteryHub 风格 Flyout 的聚合摘要 JSON
    nlohmann::json buildFlyoutSummary() const;

private:
    OmniSuiteHost() = default;
    ~OmniSuiteHost() { shutdown(); }
    OmniSuiteHost(const OmniSuiteHost&) = delete;
    OmniSuiteHost& operator=(const OmniSuiteHost&) = delete;

    void registerRpcHandlers();
    void loadConfigsAndApply();

    // 各子模块热启停与重配
    void applyBatteryHubState();
    void applySystemAutoState();
    void applyPerfGuardState();
    void syncDesktopWidgetState();
    void applyQuickHideState();
    void applyMagnifierState();
    void applyFeedbackState();
    nlohmann::json feedbackState() const;

    // BatteryHub 后台扫描与通知
    void startBatteryWorker();
    void stopBatteryWorker();
    void batteryWorkerLoop();
    nlohmann::json runBatteryScanOnce();
    nlohmann::json runHidInspectOnce();
    void loadBatteryCoreDll();
    void unloadBatteryCoreDll();

    // SystemAuto 触发处理（先不抢焦点确认窗，再执行）
    void onDisplayRuleTriggered(const ::omnitool::system_auto::DisplayRule& rule);
    void onNetworkFailoverTriggered(const ::omnitool::system_auto::NetworkFailoverConfig& cfg, const std::string& reason);
    bool applyDisplaySnapshotByName(const std::string& snapshotFile, std::string& outError);

    // PerfGuard 后台采样与阈值取证
    void startPerfWorker();
    void stopPerfWorker();
    void perfWorkerLoop();

    // QuickHide 热键绑定与补藏监视
    void registerQuickHideHotkeys();
    void unregisterQuickHideHotkeys();
    void startQuickHideWatcher();
    void stopQuickHideWatcher();
    void quickHideWatcherLoop();

    std::filesystem::path snapshotsDir() const;
    std::filesystem::path perfDir() const;
    std::filesystem::path quickHideDir() const;
    std::filesystem::path batteryTrayAssetsDir() const;

    HWND m_hwnd = nullptr;
    HINSTANCE m_hInstance = nullptr;
    std::filesystem::path m_dataDir;
    std::atomic<bool> m_initialized{false};
    std::atomic<bool> m_shuttingDown{false};

    // 模块开关（原子缓存，默认全部关闭，按需热启停）
    std::atomic<bool> m_batteryEnabled{false};
    std::atomic<bool> m_systemAutoEnabled{false};
    std::atomic<bool> m_perfEnabled{false};
    std::atomic<bool> m_quickHideEnabled{false};
    std::atomic<bool> m_magnifierEnabled{false};
    std::atomic<bool> m_petEnabled{false};
    std::atomic<bool> m_mouseSoundEnabled{false};
    std::atomic<bool> m_keyboardSoundEnabled{false};
    DesktopPet m_pet;
    InputSounds m_sounds;

    // BatteryHub 状态
    HMODULE m_batteryDll = nullptr;
    using FnScanJson = int(__cdecl*)(uint8_t includeLaptop, uint8_t includeBle, char* outBuf, size_t outCap);
    using FnInspectJson = int(__cdecl*)(char* outBuf, size_t outCap);
    FnScanJson m_fnScan = nullptr;
    FnInspectJson m_fnInspect = nullptr;
    ::omnitool::tray::MultiSlotTrayManager m_multiTray;
    std::atomic<bool> m_batteryWorkerRunning{false};
    std::atomic<bool> m_batteryScanRequested{false};
    std::thread m_batteryWorker;
    mutable std::mutex m_batteryMutex;
    nlohmann::json m_lastBatteries = nlohmann::json::array();
    std::unordered_map<std::string, int64_t> m_lowBatteryNotifiedAt;

    // SystemAuto 状态
    ::omnitool::system_auto::SystemAutoScheduler m_scheduler;
    std::atomic<bool> m_confirmInFlight{false};

    // PerfGuard 状态
    ::omnitool::perf::PerfSampler m_perfSampler;
    ::omnitool::perf::TaskbarPerfBar m_perfBar;
    std::atomic<bool> m_perfWorkerRunning{false};
    std::thread m_perfWorker;
    mutable std::mutex m_perfMutex;
    std::deque<::omnitool::perf::PerfSample> m_perfHistory;
    ::omnitool::perf::PerfSample m_lastPerfSample{};
    bool m_hasPerfSample = false;
    std::chrono::steady_clock::time_point m_lastSnapAt{};
    std::chrono::steady_clock::time_point m_lastAlertAt{};

    // QuickHide 状态
    std::unique_ptr<::omnitool::quickhide::QuickHideEngine> m_quickHide;
    std::atomic<bool> m_qhWatcherRunning{false};
    std::thread m_qhWatcher;

    // Magnifier 状态
    ::omnitool::magnifier::ScreenMagnifierEngine m_magnifier;
};

} // namespace tools3000::omni

#include "omni/OmniSuiteHost.h"

#include "core/config/ConfigManager.h"
#include "core/events/MainThreadDispatcher.h"
#include "core/hotkey/HotkeyManager.h"
#include "core/hotkey/MouseHook.h"
#include "core/ipc/MessageBridge.h"
#include "core/logger/Logger.h"
#include "core/utils/WinUtils.h"
#include "tray/TrayIcon.h"
#include "ui/SettingsWindow.h"
#include "ui/TrayWindow.h"

#include <dbt.h>
#include <shellapi.h>
#include <shlobj.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string_view>

namespace tools3000::omni {

using json = nlohmann::json;
using tools3000::core::ConfigManager;
using tools3000::core::HotkeyDef;
using tools3000::core::HotkeyManager;
using tools3000::core::MainThreadDispatcher;
using tools3000::core::MessageBridge;
using tools3000::core::WinUtils;

namespace {

constexpr const char* kHkQuickHide = "QuickHide: 一键隐藏";
constexpr const char* kHkQuickShow = "QuickHide: 一键还原";
constexpr const char* kHkQuickScale = "QuickHide: 等比缩放";

std::wstring utf8ToWide(const std::string& s) {
    return WinUtils::utf8ToWstring(s);
}

std::string wideToUtf8(const std::wstring& w) {
    return WinUtils::wstringToUtf8(w);
}

uint8_t weekdayArrayToMask(const json& arr) {
    if (!arr.is_array()) return 0x7F;
    uint8_t mask = 0;
    for (const auto& item : arr) {
        if (item.is_number_integer()) {
            int d = item.get<int>();
            if (d >= 0 && d <= 6) mask |= static_cast<uint8_t>(1u << d);
        }
    }
    return mask;
}

json maskToWeekdayArray(uint8_t mask) {
    json arr = json::array();
    for (int d = 0; d <= 6; ++d) {
        if (mask & (1u << d)) arr.push_back(d);
    }
    return arr;
}

std::string trimAscii(std::string s) {
    auto notSpace = [](unsigned char c) { return !std::isspace(c); };
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), notSpace));
    s.erase(std::find_if(s.rbegin(), s.rend(), notSpace).base(), s.end());
    return s;
}

std::vector<std::string> splitCommaList(const std::string& raw) {
    std::vector<std::string> out;
    std::stringstream ss(raw);
    std::string item;
    while (std::getline(ss, item, ',')) {
        item = trimAscii(item);
        if (!item.empty()) out.push_back(item);
    }
    return out;
}

int parseWeekdayName(const std::string& name) {
    if (name == "Sunday") return 0;
    if (name == "Monday") return 1;
    if (name == "Tuesday") return 2;
    if (name == "Wednesday") return 3;
    if (name == "Thursday") return 4;
    if (name == "Friday") return 5;
    if (name == "Saturday") return 6;
    return -1;
}

std::filesystem::path findLegacyQuickHideIni() {
    std::vector<std::filesystem::path> candidates;
    wchar_t appData[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appData))) {
        candidates.push_back(std::filesystem::path(appData) / L"quickHide" / L"quickHide.ini");
    }
    auto exeDir = WinUtils::getExeDirectory();
    candidates.push_back(exeDir / L"quickHide.ini");
    candidates.push_back(exeDir.parent_path() / L"qh" / L"quickHide.ini");
    candidates.push_back(exeDir.parent_path().parent_path() / L"qh" / L"quickHide.ini");
    candidates.push_back(std::filesystem::path(L"D:\\code\\local\\mytool\\qh\\quickHide.ini"));

    std::error_code ec;
    for (const auto& p : candidates) {
        if (!p.empty() && std::filesystem::is_regular_file(p, ec) && !ec) {
            return p;
        }
        ec.clear();
    }
    return {};
}

std::filesystem::path findLegacyMyToolDir() {
    auto exeDir = WinUtils::getExeDirectory();
    std::vector<std::filesystem::path> candidates = {
        exeDir.parent_path() / L"publish",
        exeDir.parent_path().parent_path() / L"publish",
        std::filesystem::path(L"D:\\code\\local\\mytool\\publish"),
    };
    std::error_code ec;
    for (const auto& d : candidates) {
        if (!d.empty() && std::filesystem::is_regular_file(d / L"config.json", ec) && !ec) {
            return d;
        }
        ec.clear();
    }
    return {};
}

void migrateLegacyMyToolIfPresent(const std::filesystem::path& dataDir) {
    const auto legacyDir = findLegacyMyToolDir();
    if (legacyDir.empty()) return;

    std::error_code ec;
    const auto targetSnapDir = dataDir / L"snapshots";
    std::filesystem::create_directories(targetSnapDir, ec);
    const auto legacySnapDir = legacyDir / L"snapshots";
    if (std::filesystem::is_directory(legacySnapDir, ec) && !ec) {
        for (const auto& entry : std::filesystem::directory_iterator(legacySnapDir, ec)) {
            if (!entry.is_regular_file()) continue;
            if (entry.path().extension() == L".dsc") {
                const auto dst = targetSnapDir / entry.path().filename();
                if (!std::filesystem::exists(dst, ec)) {
                    std::filesystem::copy_file(entry.path(), dst, std::filesystem::copy_options::overwrite_existing, ec);
                }
            }
        }
    }

    try {
        std::ifstream ifs(legacyDir / L"config.json");
        if (!ifs.is_open()) return;
        json oldCfg = json::parse(ifs, nullptr, false);
        if (!oldCfg.is_object()) return;

        auto& cfg = ConfigManager::instance();
        auto importRule = [&](const char* srcKey, const std::string& dstPrefix) {
            if (!oldCfg.contains(srcKey) || !oldCfg[srcKey].is_object()) return;
            const auto& r = oldCfg[srcKey];
            if (r.contains("Name") && r["Name"].is_string()) cfg.set(dstPrefix + "/name", r["Name"].get<std::string>());
            if (r.contains("Time") && r["Time"].is_string()) cfg.set(dstPrefix + "/time", r["Time"].get<std::string>());
            if (r.contains("SnapshotFile") && r["SnapshotFile"].is_string()) cfg.set(dstPrefix + "/snapshotFile", r["SnapshotFile"].get<std::string>());
            if (r.contains("Enabled") && r["Enabled"].is_boolean()) cfg.set(dstPrefix + "/enabled", r["Enabled"].get<bool>());
            if (r.contains("Weekdays") && r["Weekdays"].is_array()) {
                json days = json::array();
                for (const auto& w : r["Weekdays"]) {
                    if (w.is_string()) {
                        int d = parseWeekdayName(w.get<std::string>());
                        if (d >= 0) days.push_back(d);
                    }
                }
                if (!days.empty()) cfg.set(dstPrefix + "/weekdays", days);
            }
        };
        importRule("MorningRule", "/omni/systemAuto/morningRule");
        importRule("NightRule", "/omni/systemAuto/nightRule");

        if (oldCfg.contains("Network") && oldCfg["Network"].is_object()) {
            const auto& n = oldCfg["Network"];
            if (n.contains("Enabled") && n["Enabled"].is_boolean()) cfg.set("/omni/systemAuto/network/enabled", n["Enabled"].get<bool>());
            if (n.contains("Ssid") && n["Ssid"].is_string()) cfg.set("/omni/systemAuto/network/ssid", n["Ssid"].get<std::string>());
            if (n.contains("PollSeconds") && n["PollSeconds"].is_number_integer()) cfg.set("/omni/systemAuto/network/pollSeconds", n["PollSeconds"].get<int>());
            if (n.contains("WatchNoInternet") && n["WatchNoInternet"].is_boolean()) cfg.set("/omni/systemAuto/network/watchNoInternet", n["WatchNoInternet"].get<bool>());
            if (n.contains("NoInternetFailThreshold") && n["NoInternetFailThreshold"].is_number_integer()) cfg.set("/omni/systemAuto/network/noInternetFailThreshold", n["NoInternetFailThreshold"].get<int>());
            if (n.contains("PingHost") && n["PingHost"].is_string()) cfg.set("/omni/systemAuto/network/pingHost", n["PingHost"].get<std::string>());
            if (n.contains("RevertWhenWiredBack") && n["RevertWhenWiredBack"].is_boolean()) cfg.set("/omni/systemAuto/network/revertWhenWiredBack", n["RevertWhenWiredBack"].get<bool>());
            if (n.contains("CooldownMinutes") && n["CooldownMinutes"].is_number_integer()) cfg.set("/omni/systemAuto/network/cooldownMinutes", n["CooldownMinutes"].get<int>());
        }
        if (oldCfg.contains("Popup") && oldCfg["Popup"].is_object()) {
            const auto& p = oldCfg["Popup"];
            if (p.contains("Position") && p["Position"].is_string()) cfg.set("/omni/systemAuto/popupPosition", p["Position"].get<std::string>());
            if (p.contains("ConfirmSeconds") && p["ConfirmSeconds"].is_number_integer()) cfg.set("/omni/systemAuto/confirmSeconds", p["ConfirmSeconds"].get<int>());
            if (p.contains("SkipConfirm") && p["SkipConfirm"].is_boolean()) cfg.set("/omni/systemAuto/skipConfirm", p["SkipConfirm"].get<bool>());
        }
        if (oldCfg.contains("Perf") && oldCfg["Perf"].is_object()) {
            const auto& pf = oldCfg["Perf"];
            if (pf.contains("SampleSeconds") && pf["SampleSeconds"].is_number_integer()) cfg.set("/omni/perfGuard/sampleSeconds", pf["SampleSeconds"].get<int>());
            if (pf.contains("SnapshotPercent") && pf["SnapshotPercent"].is_number_integer()) cfg.set("/omni/perfGuard/snapshotPercent", pf["SnapshotPercent"].get<int>());
            if (pf.contains("AlertPercent") && pf["AlertPercent"].is_number_integer()) cfg.set("/omni/perfGuard/alertPercent", pf["AlertPercent"].get<int>());
            if (pf.contains("HistoryKeepDays") && pf["HistoryKeepDays"].is_number_integer()) cfg.set("/omni/perfGuard/historyKeepDays", pf["HistoryKeepDays"].get<int>());
            cfg.set("/omni/perfGuard/showWidget", false);
            cfg.set("/omni/perfGuard/dockMode", std::string("topRight"));
        }
        LOG_INFO("[OmniSuite] Migrated legacy MyTool config & snapshots from {}", wideToUtf8(legacyDir.wstring()));
    } catch (...) {
        // 迁移失败绝不阻塞启动
    }
}

} // namespace

bool OmniSuiteHost::importLegacyQuickHideIni(std::string* outSummary) {
    const auto iniPath = findLegacyQuickHideIni();
    if (iniPath.empty()) {
        if (outSummary) *outSummary = "not_found";
        return false;
    }

    std::ifstream ifs(iniPath);
    if (!ifs.is_open()) return false;

    std::string section;
    std::vector<std::string> processes;
    std::vector<std::string> keywords;
    std::vector<std::string> exclusions;
    std::vector<std::string> extraClasses;
    std::string hideHk, showHk, scaleHk;
    bool hasHideHk = false, hasShowHk = false, hasScaleHk = false;
    int watchMs = 500;
    bool restoreOnExit = true;
    bool muteOnHide = false;
    bool suspendOnHide = false;
    bool showBgProcs = false;
    bool hideTaskbarWhenScaled = false;
    std::string listMode = "process";
    json scaleMap = json::object();

    std::string line;
    bool firstLine = true;
    while (std::getline(ifs, line)) {
        if (firstLine) {
            firstLine = false;
            if (line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF &&
                static_cast<unsigned char>(line[1]) == 0xBB && static_cast<unsigned char>(line[2]) == 0xBF) {
                line.erase(0, 3);
            }
        }
        line = trimAscii(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        if (line.front() == '[' && line.back() == ']') {
            section = trimAscii(line.substr(1, line.size() - 2));
            continue;
        }
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = trimAscii(line.substr(0, eq));
        const std::string val = trimAscii(line.substr(eq + 1));

        if (section == "Targets") {
            if (key == "Processes") processes = splitCommaList(val);
            else if (key == "ProcessKeywords") keywords = splitCommaList(val);
            else if (key == "ProcessExclusions") exclusions = splitCommaList(val);
            else if (key == "ExtraClasses") extraClasses = splitCommaList(val);
        } else if (section == "ProcessScale") {
            try {
                std::string pn = ::omnitool::quickhide::QuickHideEngine::normalizeProcName(key);
                int pct = std::clamp(std::stoi(val), 25, 100);
                if (!pn.empty()) scaleMap[pn] = pct;
            } catch (...) {}
        } else if (section == "Hotkeys") {
            if (key == "Hide") { hideHk = val; hasHideHk = true; }
            else if (key == "Show") { showHk = val; hasShowHk = true; }
            else if (key == "Scale") { scaleHk = val; hasScaleHk = true; }
        } else if (section == "Options") {
            if (key == "WatchIntervalMs") {
                try { watchMs = std::clamp(std::stoi(val), 150, 3000); } catch (...) {}
            } else if (key == "RestoreOnExit") {
                restoreOnExit = (val == "1" || val == "true");
            } else if (key == "MuteOnHide") {
                muteOnHide = (val == "1" || val == "true");
            } else if (key == "SuspendOnHide") {
                suspendOnHide = (val == "1" || val == "true");
            } else if (key == "ShowBackgroundProcs") {
                showBgProcs = (val == "1" || val == "true");
            } else if (key == "HideTaskbarWhenScaled") {
                hideTaskbarWhenScaled = (val == "1" || val == "true");
            } else if (key == "ListMode") {
                listMode = (val == "window") ? "window" : "process";
            }
        }
    }

    auto& cfg = ConfigManager::instance();
    cfg.set("/omni/quickHide/processes", processes);
    cfg.set("/omni/quickHide/processKeywords", keywords);
    cfg.set("/omni/quickHide/processExclusions", exclusions);
    cfg.set("/omni/quickHide/extraClasses", extraClasses);
    if (!scaleMap.empty()) cfg.set("/omni/quickHide/scale", scaleMap);
    if (hasHideHk) cfg.set("/omni/quickHide/hideHotkey", hideHk);
    if (hasShowHk) cfg.set("/omni/quickHide/showHotkey", showHk);
    if (hasScaleHk) cfg.set("/omni/quickHide/scaleHotkey", scaleHk);
    cfg.set("/omni/quickHide/watchIntervalMs", watchMs);
    cfg.set("/omni/quickHide/restoreOnExit", restoreOnExit);
    cfg.set("/omni/quickHide/muteOnHide", muteOnHide);
    cfg.set("/omni/quickHide/suspendOnHide", suspendOnHide);
    cfg.set("/omni/quickHide/showBackgroundProcs", showBgProcs);
    cfg.set("/omni/quickHide/hideTaskbarWhenScaled", hideTaskbarWhenScaled);
    cfg.set("/omni/quickHide/listMode", listMode);
    cfg.set("/omni/quickHide/importedFrom", wideToUtf8(iniPath.wstring()));

    if (outSummary) {
        *outSummary = wideToUtf8(iniPath.wstring());
    }
    LOG_INFO("[OmniSuite] Imported legacy quickHide.ini from {} (processes={}, hide={}, show={}, scale={})",
             wideToUtf8(iniPath.wstring()), processes.size(), hideHk, showHk, scaleHk);
    return true;
}

void OmniSuiteHost::ensureColdStartAndMigrateOnce(const std::filesystem::path& dataDir) {
    auto& cfg = ConfigManager::instance();
    constexpr int kBootstrapVersion = 4;
    if (cfg.get<int>("/omni/bootstrapVersion", 0) >= kBootstrapVersion) {
        return;
    }

    // 1. 全功能默认关闭（极简冷启动、零冗余线程/子进程/钩子）
    const char* disabledPluginKeys[] = {
        "/plugins/capture/enabled",
        "/plugins/search/enabled",
        "/search/enabled",
        "/plugins/clipboard/enabled",
        "/clipboard/enabled",
        "/plugins/gesture/enabled",
        "/plugins/keycast/enabled",
        "/keycast/enabled",
        "/general/keycastEnabled",
        "/plugins/dialogenhancer/enabled",
        "/plugins/dialog_enhancer/enabled",
        "/dialog/enabled",
        "/plugins/text_expander/enabled",
        "/plugins/textexpander/enabled",
        "/textExpander/enabled",
        "/plugins/spotlight/enabled",
        "/spotlight/enabled",
        "/plugins/quick_look/enabled",
        "/quicklook/enabled",
        "/plugins/file_locksmith/enabled",
        "/general/shellMenuLocksmithEnabled",
        "/plugins/remote_boost/enabled",
        "/plugins/remote/enabled",
        "/remote_boost/enabled",
        "/plugins/window_manager/enabled",
        "/windowManager/enabled",
        "/plugins/keyboard_remapper/enabled",
        "/keyboardRemapper/enabled",
        "/plugins/picasa_viewer/enabled",
        "/picasa_viewer/enabled",
        "/hotcorner/enabled",
        "/plugins/battery_hub/enabled",
        "/omni/batteryHub/enabled",
        "/plugins/system_auto/enabled",
        "/omni/systemAuto/enabled",
        "/plugins/perf_guard/enabled",
        "/omni/perfGuard/enabled",
        "/plugins/quick_hide/enabled",
        "/omni/quickHide/enabled",
        "/plugins/screen_magnifier/enabled",
        "/omni/magnifier/enabled",
        "/plugins/desktop_pet/enabled",
        "/plugins/mouse_sound/enabled",
        "/plugins/keyboard_sound/enabled",
    };
    for (const char* k : disabledPluginKeys) {
        cfg.set<bool>(k, false);
    }

    // 2. 零默认热键抢占：清空全部预设快捷键，由用户在开启各功能后按习惯自行绑定
    const char* clearedHotkeys[] = {
        "/hotkeys/Screenshot",
        "/hotkeys/Repeat Last Capture",
        "/hotkeys/Record",
        "/hotkeys/Quick Fullscreen Record",
        "/hotkeys/Record Pause",
        "/hotkeys/Record Snapshot",
        "/hotkeys/OCR",
        "/hotkeys/Pin Toggle",
        "/hotkeys/Pin Paste",
        "/hotkeys/Pin Hide All",
        "/hotkeys/Pin Arrange",
        "/hotkeys/Mute System Audio",
        "/hotkeys/Mute Microphone",
        "/hotkeys/Pause Gestures",
        "/hotkeys/Toggle Search",
        "/hotkeys/Search In Current Folder",
        "/hotkeys/Toggle Clipboard",
        "/hotkeys/Paste Queue Next",
        "/hotkeys/Toggle Paste Queue Recording",
        "/hotkeys/Paste Queue Auto-Fill Tab",
        "/hotkeys/Toggle Spotlight",
        "/spotlight/triggerHotkey",
        "/hotkeys/Translate Selection",
        "/dialog/quickJumpHotkey",
        "/dialog/inlineSearchHotkey",
        "/omni/quickHide/hideHotkey",
        "/omni/quickHide/showHotkey",
        "/omni/quickHide/scaleHotkey",
    };
    for (const char* hk : clearedHotkeys) {
        cfg.set<std::string>(hk, "");
    }
    cfg.set<bool>("/spotlight/triggerDoubleCtrl", false);

    // 3. 独立版默认不弹新手引导、启用自有 GitHub Releases 检查更新（仅提示不自动下载）、零第三方遥测，
    //    并默认开启管理员权限启动（直接兼容提权窗口）
    cfg.set<bool>("/app/onboardingCompleted", true);
    cfg.set<bool>("/general/showOnboarding", false);
    cfg.set<bool>("/general/runAsAdmin", true);
    cfg.set<bool>("/general/checkUpdates", true);
    cfg.set<bool>("/general/autoDownloadUpdates", false);
    cfg.set<bool>("/general/anonymousUpdatePing", false);
    cfg.set<bool>("/general/showChangelogOnUpdate", true);

    // 4. 外设电量默认走桌面右上角磨砂卡片（不遮挡其他窗口、不乱塞托盘多图标）；性能卡片默认关闭
    cfg.set<bool>("/omni/batteryHub/showTrayIcons", false);
    cfg.set<bool>("/omni/batteryHub/showDesktopWidget", true);
    cfg.set<bool>("/omni/perfGuard/showWidget", false);
    cfg.set<std::string>("/omni/perfGuard/dockMode", "topRight");
    cfg.set<int>("/omni/perfGuard/monitorIndex", 0);

    // 5. 自动无损迁入用户现存 quickHide.ini（快捷键、目标进程、额外类名）与原 MyTool 配置/快照
    (void)importLegacyQuickHideIni(nullptr);
    migrateLegacyMyToolIfPresent(dataDir);

    cfg.set<int>("/omni/bootstrapVersion", kBootstrapVersion);
    (void)cfg.flush();
    LOG_INFO("[OmniSuite] Applied cold-start all-off defaults & legacy config migration (v{})", kBootstrapVersion);
}

OmniSuiteHost& OmniSuiteHost::instance() {
    static OmniSuiteHost inst;
    return inst;
}

std::filesystem::path OmniSuiteHost::snapshotsDir() const {
    return m_dataDir / L"snapshots";
}

std::filesystem::path OmniSuiteHost::perfDir() const {
    return m_dataDir / L"perf";
}

std::filesystem::path OmniSuiteHost::quickHideDir() const {
    return m_dataDir / L"quickhide";
}

std::filesystem::path OmniSuiteHost::batteryTrayAssetsDir() const {
    auto exeDir = WinUtils::getExeDirectory();
    auto p1 = exeDir / L"resources" / L"battery_tray";
    if (std::filesystem::exists(p1)) return p1;
    auto p2 = exeDir.parent_path() / L"resources" / L"battery_tray";
    if (std::filesystem::exists(p2)) return p2;
    return p1;
}

void OmniSuiteHost::initialize(HWND messageHwnd, HINSTANCE hInstance, const std::filesystem::path& dataDir) {
    if (m_initialized.exchange(true)) return;
    m_shuttingDown.store(false);
    m_hwnd = messageHwnd;
    m_hInstance = hInstance;
    m_dataDir = dataDir;

    std::error_code ec;
    std::filesystem::create_directories(snapshotsDir(), ec);
    std::filesystem::create_directories(perfDir(), ec);
    std::filesystem::create_directories(quickHideDir(), ec);

    // 放行多槽位托盘消息跨越 UIPI（提权运行时同样可响应任务栏点击）
    ChangeWindowMessageFilterEx(m_hwnd, WM_OMNI_BATTERY_TRAY, MSGFLT_ALLOW, nullptr);

    // 初始化 BatteryHub 风格多槽位固定 GUID 托盘管理器
    m_multiTray.initialize(
        m_hwnd,
        WM_OMNI_BATTERY_TRAY,
        batteryTrayAssetsDir().wstring(),
        [this](int /*slotIdx*/, const RECT& iconRect) {
            int anchorX = (iconRect.left + iconRect.right) / 2;
            int anchorY = iconRect.top;
            MainThreadDispatcher::instance().post([this, anchorX, anchorY]() {
                if (m_shuttingDown.load()) return;
                tools3000::ui::TrayWindow::instance().show(m_hInstance, anchorX, anchorY);
            });
        },
        [this](int /*slotIdx*/, POINT pt) {
            MainThreadDispatcher::instance().post([pt]() {
                tools3000::tray::TrayIcon::instance().showContextMenu(pt.x, pt.y);
            });
        });

    registerRpcHandlers();
    loadConfigsAndApply();
    LOG_INFO("[OmniSuite] Integrated subsystems initialized");
}

void OmniSuiteHost::shutdown() {
    if (!m_initialized.exchange(false)) return;
    m_shuttingDown.store(true);
    tools3000::core::MouseHook::instance().setFeedbackCallback(nullptr);

    stopBatteryWorker();
    m_multiTray.shutdown();
    unloadBatteryCoreDll();

    m_scheduler.stop();

    stopPerfWorker();
    m_perfBar.destroy();

    stopQuickHideWatcher();
    unregisterQuickHideHotkeys();
    m_quickHide.reset();

    m_magnifier.shutdown();
    m_pet.hide();
    m_sounds.configure(0, 0);
    LOG_INFO("[OmniSuite] Integrated subsystems shutdown complete");
}

bool OmniSuiteHost::handleWindowMessage(HWND /*hwnd*/, UINT msg, WPARAM wp, LPARAM lp, UINT wmTaskbarCreated) {
    if (!m_initialized.load() || m_shuttingDown.load()) return false;

    if (msg == WM_OMNI_BATTERY_TRAY) {
        return m_multiTray.handleTrayCallback(wp, lp);
    }
    if (msg == WM_DISPLAYCHANGE) {
        m_perfBar.onDisplayChanged();
        return false;
    }
    if (msg == WM_SETTINGCHANGE) {
        m_multiTray.handleSettingChange();
        m_perfBar.onDisplayChanged();
        return false; // 允许宿主继续处理主题变更
    }
    if (wmTaskbarCreated != 0 && msg == wmTaskbarCreated) {
        m_multiTray.handleTaskbarCreated();
        return false;
    }
    if (msg == WM_DEVICECHANGE && (wp == DBT_DEVNODES_CHANGED || wp == DBT_DEVICEARRIVAL || wp == DBT_DEVICEREMOVECOMPLETE)) {
        if (m_batteryEnabled.load()) {
            m_batteryScanRequested.store(true);
        }
        return false;
    }
    return false;
}

void OmniSuiteHost::onInputActivity(WPARAM wp) noexcept {
    if (!m_initialized.load(std::memory_order_relaxed)) return;
    const bool pet = m_petEnabled.load(std::memory_order_relaxed);
    if (wp == WM_MOUSEMOVE) {
        if (!pet) return;
        // Don't queue a task for every report from a high polling rate mouse.
        static thread_local ULONGLONG lastMove = 0;
        const auto now = GetTickCount64();
        if (now - lastMove < 40) return;
        lastMove = now;
        MainThreadDispatcher::instance().postDeferred([this]() {
            if (!m_shuttingDown.load()) m_pet.onMouseMove();
        });
        return;
    }
    const bool key = wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN;
    const bool click = wp == WM_LBUTTONDOWN || wp == WM_RBUTTONDOWN ||
                       wp == WM_MBUTTONDOWN || wp == WM_XBUTTONDOWN;
    if ((key && (pet || m_keyboardSoundEnabled.load())) || (click && (pet || m_mouseSoundEnabled.load()))) {
        MainThreadDispatcher::instance().postDeferred([this, key]() {
            if (m_shuttingDown.load()) return;
            if (key) m_pet.onKey();
            else m_pet.onMouseClick();
            m_sounds.play(key);
        });
    }
}

void OmniSuiteHost::onLowLevelMouseEvent(WPARAM wp) noexcept {
    if (!m_magnifierEnabled.load(std::memory_order_relaxed) || !m_initialized.load(std::memory_order_relaxed)) {
        return;
    }
    if (wp == WM_MBUTTONDOWN) {
        MainThreadDispatcher::instance().postDeferred([this]() {
            if (!m_shuttingDown.load() && m_magnifierEnabled.load()) {
                m_magnifier.startAtCursor();
            }
        });
    } else if (wp == WM_MBUTTONUP) {
        MainThreadDispatcher::instance().postDeferred([this]() {
            m_magnifier.stop();
        });
    }
}

bool OmniSuiteHost::isModuleEnabled(const std::string& moduleId) const {
    if (moduleId == "battery_hub") return m_batteryEnabled.load();
    if (moduleId == "system_auto") return m_systemAutoEnabled.load();
    if (moduleId == "perf_guard") return m_perfEnabled.load();
    if (moduleId == "quick_hide") return m_quickHideEnabled.load();
    if (moduleId == "screen_magnifier") return m_magnifierEnabled.load();
    if (moduleId == "desktop_pet") return m_petEnabled.load();
    if (moduleId == "mouse_sound") return m_mouseSoundEnabled.load();
    if (moduleId == "keyboard_sound") return m_keyboardSoundEnabled.load();
    return false;
}

bool OmniSuiteHost::setModuleEnabled(const std::string& moduleId, bool enabled) {
    auto& cfg = ConfigManager::instance();
    if (moduleId == "battery_hub") {
        cfg.set("/plugins/battery_hub/enabled", enabled);
        cfg.set("/omni/batteryHub/enabled", enabled);
        m_batteryEnabled.store(enabled);
        applyBatteryHubState();
        return true;
    }
    if (moduleId == "system_auto") {
        cfg.set("/plugins/system_auto/enabled", enabled);
        cfg.set("/omni/systemAuto/enabled", enabled);
        m_systemAutoEnabled.store(enabled);
        applySystemAutoState();
        return true;
    }
    if (moduleId == "perf_guard") {
        cfg.set("/plugins/perf_guard/enabled", enabled);
        cfg.set("/omni/perfGuard/enabled", enabled);
        m_perfEnabled.store(enabled);
        applyPerfGuardState();
        return true;
    }
    if (moduleId == "quick_hide") {
        cfg.set("/plugins/quick_hide/enabled", enabled);
        cfg.set("/omni/quickHide/enabled", enabled);
        m_quickHideEnabled.store(enabled);
        applyQuickHideState();
        return true;
    }
    if (moduleId == "desktop_pet" || moduleId == "mouse_sound" || moduleId == "keyboard_sound") {
        if (!cfg.set("/plugins/" + moduleId + "/enabled", enabled)) return false;
        applyFeedbackState();
        return true;
    }
    if (moduleId == "screen_magnifier") {
        cfg.set("/plugins/screen_magnifier/enabled", enabled);
        cfg.set("/omni/magnifier/enabled", enabled);
        m_magnifierEnabled.store(enabled);
        applyMagnifierState();
        return true;
    }
    return false;
}

json OmniSuiteHost::buildBuiltinModuleStatuses() const {
    auto makeItem = [](const char* id, const char* name, bool enabled, std::vector<std::string> caps) {
        return json{
            {"id", id},
            {"name", name},
            {"version", "1.0.0"},
            {"fileName", "builtin"},
            {"abiVersion", 1},
            {"capabilities", caps},
            {"permissions", json::array()},
            {"executionModel", "trusted-native-in-process"},
            {"enabled", enabled},
            {"active", enabled},
            {"restartRequired", false},
            {"state", enabled ? "running" : "disabled"},
            {"error", ""}
        };
    };
    return json::array({
        makeItem("battery_hub", "外设电量监控 (BatteryHub)", m_batteryEnabled.load(),
                 {"hid-battery", "ble-gatt", "multi-slot-tray", "flyout"}),
        makeItem("system_auto", "多屏调度与断网连 WiFi", m_systemAutoEnabled.load(),
                 {"ccd-display-snapshot", "weekday-scheduler", "wifi-failover"}),
        makeItem("perf_guard", "内存取证与任务栏性能条", m_perfEnabled.load(),
                 {"commit-forensics", "taskbar-perf-bar", "csv-history"}),
        makeItem("quick_hide", "QuickHide 老板键隐匿", m_quickHideEnabled.load(),
                 {"window-hide", "audio-mute", "proportional-scale"}),
        makeItem("screen_magnifier", "中键屏幕放大镜", m_magnifierEnabled.load(),
                 {"magnification-lens", "middle-click-zoom"}),
        makeItem("desktop_pet", "桌面宠物", m_petEnabled.load(), {"desktop-pet"}),
        makeItem("mouse_sound", "鼠标音效", m_mouseSoundEnabled.load(), {"mouse-sound"}),
        makeItem("keyboard_sound", "键盘音效", m_keyboardSoundEnabled.load(), {"keyboard-sound"})
    });
}

json OmniSuiteHost::buildFlyoutSummary() const {
    json batteries = json::array();
    {
        std::lock_guard<std::mutex> lk(m_batteryMutex);
        batteries = m_lastBatteries;
    }
    json perf = json::object();
    {
        std::lock_guard<std::mutex> lk(m_perfMutex);
        if (m_hasPerfSample) {
            perf = {
                {"cpuPercent", std::round(m_lastPerfSample.cpu_percent * 10.0) / 10.0},
                {"physicalPercent", std::round(m_lastPerfSample.physicalPercent() * 10.0) / 10.0},
                {"commitPercent", std::round(m_lastPerfSample.commitPercent() * 10.0) / 10.0},
                {"processCount", m_lastPerfSample.process_count}
            };
        }
    }
    auto& cfg = ConfigManager::instance();
    bool hasMorning = std::filesystem::exists(snapshotsDir() / utf8ToWide(cfg.get<std::string>("/omni/systemAuto/morningRule/snapshotFile", "morning.dsc")));
    bool hasNight = std::filesystem::exists(snapshotsDir() / utf8ToWide(cfg.get<std::string>("/omni/systemAuto/nightRule/snapshotFile", "night.dsc")));

    return json{
        {"batteryEnabled", m_batteryEnabled.load()},
        {"systemAutoEnabled", m_systemAutoEnabled.load()},
        {"perfEnabled", m_perfEnabled.load()},
        {"quickHideEnabled", m_quickHideEnabled.load()},
        {"magnifierEnabled", m_magnifierEnabled.load()},
        {"batteries", batteries},
        {"perf", perf},
        {"displaySnapshots", {
            {"morningName", cfg.get<std::string>("/omni/systemAuto/morningRule/name", "早上布局")},
            {"morningFile", cfg.get<std::string>("/omni/systemAuto/morningRule/snapshotFile", "morning.dsc")},
            {"morningReady", hasMorning},
            {"nightName", cfg.get<std::string>("/omni/systemAuto/nightRule/name", "晚间布局")},
            {"nightFile", cfg.get<std::string>("/omni/systemAuto/nightRule/snapshotFile", "night.dsc")},
            {"nightReady", hasNight}
        }},
        {"quickHideActive", m_quickHide ? m_quickHide->isHiddenActive() : false},
        {"quickHideHiddenCount", m_quickHide ? m_quickHide->hiddenCount() : 0}
    };
}

void OmniSuiteHost::loadConfigsAndApply() {
    auto& cfg = ConfigManager::instance();
    m_batteryEnabled.store(cfg.get<bool>("/plugins/battery_hub/enabled",
                                         cfg.get<bool>("/omni/batteryHub/enabled", false)));
    m_systemAutoEnabled.store(cfg.get<bool>("/plugins/system_auto/enabled",
                                            cfg.get<bool>("/omni/systemAuto/enabled", false)));
    m_perfEnabled.store(cfg.get<bool>("/plugins/perf_guard/enabled",
                                      cfg.get<bool>("/omni/perfGuard/enabled", false)));
    m_quickHideEnabled.store(cfg.get<bool>("/plugins/quick_hide/enabled",
                                           cfg.get<bool>("/omni/quickHide/enabled", false)));
    m_magnifierEnabled.store(cfg.get<bool>("/plugins/screen_magnifier/enabled",
                                           cfg.get<bool>("/omni/magnifier/enabled", false)));

    applyBatteryHubState();
    applySystemAutoState();
    applyPerfGuardState();
    applyQuickHideState();
    applyMagnifierState();
    applyFeedbackState();
}

json OmniSuiteHost::feedbackState() const {
    auto& cfg = ConfigManager::instance();
    return {
        {"desktop_pet", m_petEnabled.load()},
        {"mouse_sound", m_mouseSoundEnabled.load()},
        {"keyboard_sound", m_keyboardSoundEnabled.load()},
        {"petScale", std::clamp(cfg.get<int>("/omni/feedback/petScale", 100), 50, 200)},
        {"mouseVolume", std::clamp(cfg.get<int>("/omni/feedback/mouseVolume", 50), 0, 100)},
        {"keyboardVolume", std::clamp(cfg.get<int>("/omni/feedback/keyboardVolume", 50), 0, 100)}
    };
}

void OmniSuiteHost::applyFeedbackState() {
    auto& cfg = ConfigManager::instance();
    m_petEnabled.store(cfg.get<bool>("/plugins/desktop_pet/enabled", false));
    m_mouseSoundEnabled.store(cfg.get<bool>("/plugins/mouse_sound/enabled", false));
    m_keyboardSoundEnabled.store(cfg.get<bool>("/plugins/keyboard_sound/enabled", false));
    tools3000::core::MouseHook::instance().setFeedbackCallback(
        (m_petEnabled.load() || m_mouseSoundEnabled.load())
            ? +[](WPARAM message) noexcept { OmniSuiteHost::instance().onInputActivity(message); }
            : nullptr);
    MainThreadDispatcher::instance().post([this]() {
        if (m_shuttingDown.load()) return;
        const auto state = feedbackState();
        if (m_petEnabled.load()) m_pet.show(state.at("petScale").get<int>());
        else m_pet.hide();
        m_sounds.configure(m_keyboardSoundEnabled.load() ? state.at("keyboardVolume").get<int>() : 0,
                           m_mouseSoundEnabled.load() ? state.at("mouseVolume").get<int>() : 0);
    });
}

// ── BatteryHub 子系统 ────────────────────────────────────────────────────────

void OmniSuiteHost::loadBatteryCoreDll() {
    if (m_batteryDll) return;
    auto exeDir = WinUtils::getExeDirectory();
    std::filesystem::path candidates[] = {
        exeDir / L"battery_core.dll",
        exeDir / L"plugins" / L"battery_core.dll",
    };
    for (const auto& p : candidates) {
        if (std::filesystem::exists(p)) {
            m_batteryDll = LoadLibraryW(p.c_str());
            if (m_batteryDll) {
                m_fnScan = reinterpret_cast<FnScanJson>(GetProcAddress(m_batteryDll, "bh_scan_devices_json"));
                m_fnInspect = reinterpret_cast<FnInspectJson>(GetProcAddress(m_batteryDll, "bh_inspect_hid_json"));
                LOG_INFO("[OmniSuite][BatteryHub] Loaded native Rust battery engine: {}", wideToUtf8(p.wstring()));
                return;
            }
        }
    }
    LOG_WARN("[OmniSuite][BatteryHub] battery_core.dll not found, peripheral polling paused");
}

void OmniSuiteHost::unloadBatteryCoreDll() {
    m_fnScan = nullptr;
    m_fnInspect = nullptr;
    if (m_batteryDll) {
        FreeLibrary(m_batteryDll);
        m_batteryDll = nullptr;
    }
}

void OmniSuiteHost::applyBatteryHubState() {
    auto& cfg = ConfigManager::instance();
    bool enabled = m_batteryEnabled.load();
    std::string trayMode = cfg.get<std::string>("/omni/batteryHub/trayMode", "perDevice");
    bool showTrayIcons = cfg.get<bool>("/omni/batteryHub/showTrayIcons", false);
    bool showDeviceType = cfg.get<bool>("/omni/batteryHub/showDeviceType", true);

    MainThreadDispatcher::instance().post([this, enabled, trayMode, showTrayIcons, showDeviceType]() {
        if (m_shuttingDown.load()) return;
        // 铁律：主托盘图标永不隐藏，确保用户随时一眼确认 EisbarTools 正在运行
        tools3000::tray::TrayIcon::instance().setSuppressed(false);
        const bool wantExtraTray = enabled && showTrayIcons;
        m_multiTray.setMode(trayMode == "list"
                                ? ::omnitool::tray::BatteryTrayMode::List
                                : ::omnitool::tray::BatteryTrayMode::PerDevice);
        m_multiTray.setShowDeviceType(showDeviceType);
        m_multiTray.setEnabled(wantExtraTray);
    });

    syncDesktopWidgetState();

    if (enabled) {
        loadBatteryCoreDll();
        startBatteryWorker();
        m_batteryScanRequested.store(true);
    } else {
        stopBatteryWorker();
    }
}

void OmniSuiteHost::startBatteryWorker() {
    if (m_batteryWorkerRunning.exchange(true)) return;
    m_batteryWorker = std::thread(&OmniSuiteHost::batteryWorkerLoop, this);
}

void OmniSuiteHost::stopBatteryWorker() {
    if (!m_batteryWorkerRunning.exchange(false)) return;
    if (m_batteryWorker.joinable()) m_batteryWorker.join();
}

json OmniSuiteHost::runBatteryScanOnce() {
    if (!m_fnScan) loadBatteryCoreDll();
    if (!m_fnScan) return json::array();

    auto& cfg = ConfigManager::instance();
    uint8_t includeLaptop = cfg.get<bool>("/omni/batteryHub/includeLaptopBattery", true) ? 1 : 0;
    uint8_t includeBle = cfg.get<bool>("/omni/batteryHub/includeBleGatt", true) ? 1 : 0;

    std::string buf(256 * 1024, '\0');
    int len = m_fnScan(includeLaptop, includeBle, buf.data(), buf.size());
    if (len <= 0) return json::array();
    buf.resize(static_cast<size_t>(len));

    json parsed = json::parse(buf, nullptr, false);
    if (!parsed.is_array()) return json::array();

    {
        std::lock_guard<std::mutex> lk(m_batteryMutex);
        m_lastBatteries = parsed;
    }

    // 1. 推送给 BatteryHub 风格固定 GUID 多槽位托盘图标
    std::vector<::omnitool::tray::TrayBatteryBadge> badges;
    int lowThreshold = cfg.get<int>("/omni/batteryHub/lowBatteryThreshold", 20);
    bool notifyLow = cfg.get<bool>("/omni/batteryHub/lowBatteryNotify", true);
    int64_t nowSec = std::chrono::duration_cast<std::chrono::seconds>(
                         std::chrono::steady_clock::now().time_since_epoch()).count();

    for (const auto& item : parsed) {
        ::omnitool::tray::TrayBatteryBadge b;
        b.device_id = item.value("id", "");
        b.name = item.value("name", "");
        b.device_type = item.value("deviceType", "battery");
        b.capacity = item.contains("capacity") && item["capacity"].is_number_integer()
                         ? item["capacity"].get<int>()
                         : -1;
        b.charging = item.value("charging", false);
        b.offline = item.value("offline", false);
        badges.push_back(b);

        if (notifyLow && !b.offline && !b.charging && b.capacity >= 0 && b.capacity <= lowThreshold) {
            auto it = m_lowBatteryNotifiedAt.find(b.device_id);
            if (it == m_lowBatteryNotifiedAt.end() || (nowSec - it->second) >= 1800) {
                m_lowBatteryNotifiedAt[b.device_id] = nowSec;
                std::wstring title = L"外设低电量提醒";
                std::wstring msg = utf8ToWide(b.name + " 剩余电量 " + std::to_string(b.capacity) + "%，请及时充电。");
                MainThreadDispatcher::instance().post([title, msg]() {
                    tools3000::tray::TrayIcon::instance().showNotification(title, msg, NIIF_WARNING, 4000);
                });
            }
        }
    }

    std::vector<::omnitool::perf::TaskbarBatteryPill> desktopPills;
    for (const auto& b : badges) {
        if (!b.offline && b.capacity >= 0) {
            ::omnitool::perf::TaskbarBatteryPill pill;
            pill.id = b.device_id;
            pill.name = b.name;
            pill.device_type = b.device_type;
            pill.capacity = b.capacity;
            pill.charging = b.charging;
            desktopPills.push_back(std::move(pill));
        }
    }

    MainThreadDispatcher::instance().post([this, badges = std::move(badges), desktopPills = std::move(desktopPills)]() {
        if (!m_shuttingDown.load()) {
            m_multiTray.updateDevices(badges);
            m_perfBar.updateBatteries(desktopPills);
        }
    });

    // 2. 广播实时事件给 Flyout 与设置中心页面
    MessageBridge::instance().pushEvent("omni.battery.updated", {{"devices", parsed}});
    return parsed;
}

json OmniSuiteHost::runHidInspectOnce() {
    if (!m_fnInspect) loadBatteryCoreDll();
    if (!m_fnInspect) return json::array();
    std::string buf(512 * 1024, '\0');
    int len = m_fnInspect(buf.data(), buf.size());
    if (len <= 0) return json::array();
    buf.resize(static_cast<size_t>(len));
    json parsed = json::parse(buf, nullptr, false);
    return parsed.is_array() ? parsed : json::array();
}

void OmniSuiteHost::batteryWorkerLoop() {
    int elapsedSec = 9999;
    while (m_batteryWorkerRunning.load()) {
        int intervalSec = (std::max)(10, ConfigManager::instance().get<int>("/omni/batteryHub/pollSeconds", 30));
        if (m_batteryScanRequested.exchange(false) || elapsedSec >= intervalSec) {
            elapsedSec = 0;
            try {
                runBatteryScanOnce();
            } catch (const std::exception& ex) {
                LOG_WARN("[OmniSuite][BatteryHub] Scan error: {}", ex.what());
            }
        }
        for (int i = 0; i < 10 && m_batteryWorkerRunning.load(); ++i) {
            if (m_batteryScanRequested.load()) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        elapsedSec++;
    }
}

// ── SystemAuto（多屏定时切换 + 断网自动连 WiFi）──────────────────────────────

void OmniSuiteHost::applySystemAutoState() {
    m_scheduler.stop();
    if (!m_systemAutoEnabled.load()) return;

    auto& cfg = ConfigManager::instance();
    std::vector<::omnitool::system_auto::DisplayRule> rules;

    ::omnitool::system_auto::DisplayRule night;
    night.name = cfg.get<std::string>("/omni/systemAuto/nightRule/name", "晚间布局");
    night.time_hhmm = cfg.get<std::string>("/omni/systemAuto/nightRule/time", "18:00");
    night.snapshot_file = cfg.get<std::string>("/omni/systemAuto/nightRule/snapshotFile", "night.dsc");
    night.enabled = cfg.get<bool>("/omni/systemAuto/nightRule/enabled", true);
    night.weekday_mask = weekdayArrayToMask(cfg.get<json>("/omni/systemAuto/nightRule/weekdays", json::array({0,1,2,3,4,5,6})));
    rules.push_back(night);

    ::omnitool::system_auto::DisplayRule morning;
    morning.name = cfg.get<std::string>("/omni/systemAuto/morningRule/name", "早上布局");
    morning.time_hhmm = cfg.get<std::string>("/omni/systemAuto/morningRule/time", "08:00");
    morning.snapshot_file = cfg.get<std::string>("/omni/systemAuto/morningRule/snapshotFile", "morning.dsc");
    morning.enabled = cfg.get<bool>("/omni/systemAuto/morningRule/enabled", true);
    morning.weekday_mask = weekdayArrayToMask(cfg.get<json>("/omni/systemAuto/morningRule/weekdays", json::array({0,1,2,3,4,5,6})));
    rules.push_back(morning);

    ::omnitool::system_auto::NetworkFailoverConfig net;
    net.enabled = cfg.get<bool>("/omni/systemAuto/network/enabled", true);
    net.target_ssid = cfg.get<std::string>("/omni/systemAuto/network/ssid", "SHJY");
    net.poll_seconds = cfg.get<int>("/omni/systemAuto/network/pollSeconds", 60);
    net.watch_no_internet = cfg.get<bool>("/omni/systemAuto/network/watchNoInternet", true);
    net.no_internet_fail_threshold = cfg.get<int>("/omni/systemAuto/network/failThreshold", 3);
    net.ping_host = cfg.get<std::string>("/omni/systemAuto/network/pingHost", "223.5.5.5");
    net.cooldown_minutes = cfg.get<int>("/omni/systemAuto/network/cooldownMinutes", 5);

    m_scheduler.configure(
        std::move(rules),
        net,
        [this](const ::omnitool::system_auto::DisplayRule& r) { onDisplayRuleTriggered(r); },
        [this](const ::omnitool::system_auto::NetworkFailoverConfig& nc, const std::string& reason) {
            onNetworkFailoverTriggered(nc, reason);
        });
    m_scheduler.start();
}

bool OmniSuiteHost::applyDisplaySnapshotByName(const std::string& snapshotFile, std::string& outError) {
    auto path = snapshotsDir() / utf8ToWide(snapshotFile);
    bool ok = ::omnitool::system_auto::DisplayCcdEngine::applySnapshot(path.wstring(), outError);
    if (ok) {
        LOG_INFO("[OmniSuite][SystemAuto] Applied display snapshot: {}", snapshotFile);
        MainThreadDispatcher::instance().post([this]() {
            if (!m_shuttingDown.load()) m_perfBar.onDisplayChanged();
        });
    } else {
        LOG_WARN("[OmniSuite][SystemAuto] Failed to apply display snapshot {}: {}", snapshotFile, outError);
    }
    return ok;
}

void OmniSuiteHost::onDisplayRuleTriggered(const ::omnitool::system_auto::DisplayRule& rule) {
    auto path = snapshotsDir() / utf8ToWide(rule.snapshot_file);
    if (!std::filesystem::exists(path)) {
        LOG_INFO("[OmniSuite][SystemAuto] Snapshot missing, skipped: {}", rule.snapshot_file);
        return;
    }
    if (::omnitool::system_auto::DisplayCcdEngine::matchesCurrent(path.wstring())) {
        LOG_INFO("[OmniSuite][SystemAuto] Layout already matches rule, skipped: {}", rule.name);
        return;
    }

    auto& cfg = ConfigManager::instance();
    bool skipConfirm = cfg.get<bool>("/omni/systemAuto/popup/skipConfirm", false);
    int secs = cfg.get<int>("/omni/systemAuto/popup/confirmSeconds", 5);
    int posVal = cfg.get<int>("/omni/systemAuto/popup/position", 0);
    auto pos = (posVal == 1) ? ::omnitool::system_auto::ConfirmPopupPosition::BottomRight
                             : ::omnitool::system_auto::ConfirmPopupPosition::ScreenCenter;

    auto execAction = [this, rule]() {
        std::string err;
        if (applyDisplaySnapshotByName(rule.snapshot_file, err)) {
            tools3000::tray::TrayIcon::instance().showNotification(
                L"显示器布局已切换", utf8ToWide("已切换到「" + rule.name + "」。"), NIIF_INFO, 3000);
        } else {
            tools3000::tray::TrayIcon::instance().showNotification(
                L"显示器切换失败", utf8ToWide(err), NIIF_ERROR, 4000);
        }
    };

    if (skipConfirm) {
        MainThreadDispatcher::instance().post(execAction);
        return;
    }
    if (m_confirmInFlight.exchange(true)) return;
    MainThreadDispatcher::instance().post([this, rule, secs, pos, execAction]() {
        ::omnitool::system_auto::NonActivatingConfirmDialog::showAsync(
            utf8ToWide("切换到「" + rule.name + "」"),
            utf8ToWide("到点了，即将切换到「" + rule.name + "」的显示器布局。"),
            secs,
            pos,
            [this, execAction](::omnitool::system_auto::ConfirmResult res) {
                m_confirmInFlight.store(false);
                if (res == ::omnitool::system_auto::ConfirmResult::Execute) {
                    execAction();
                }
            });
    });
}

void OmniSuiteHost::onNetworkFailoverTriggered(const ::omnitool::system_auto::NetworkFailoverConfig& netCfg, const std::string& reason) {
    auto& cfg = ConfigManager::instance();
    bool skipConfirm = cfg.get<bool>("/omni/systemAuto/popup/skipConfirm", false);
    int secs = cfg.get<int>("/omni/systemAuto/popup/confirmSeconds", 5);
    int posVal = cfg.get<int>("/omni/systemAuto/popup/position", 0);
    auto pos = (posVal == 1) ? ::omnitool::system_auto::ConfirmPopupPosition::BottomRight
                             : ::omnitool::system_auto::ConfirmPopupPosition::ScreenCenter;

    auto execAction = [ssid = netCfg.target_ssid]() {
        std::thread([ssid]() {
            std::string msg;
            bool ok = ::omnitool::system_auto::WifiFailoverEngine::connectWifi(ssid, msg);
            MainThreadDispatcher::instance().post([ok, ssid, msg]() {
                tools3000::tray::TrayIcon::instance().showNotification(
                    ok ? L"正在连接 WiFi" : L"连接 WiFi 失败",
                    utf8ToWide(ok ? ("已发起连接「" + ssid + "」。") : msg),
                    ok ? NIIF_INFO : NIIF_WARNING,
                    3500);
            });
        }).detach();
    };

    if (skipConfirm) {
        execAction();
        return;
    }
    if (m_confirmInFlight.exchange(true)) return;
    MainThreadDispatcher::instance().post([this, netCfg, reason, secs, pos, execAction]() {
        ::omnitool::system_auto::NonActivatingConfirmDialog::showAsync(
            L"有线网络异常",
            utf8ToWide(reason + "，即将自动连接 WiFi「" + netCfg.target_ssid + "」。"),
            secs,
            pos,
            [this, execAction](::omnitool::system_auto::ConfirmResult res) {
                m_confirmInFlight.store(false);
                if (res == ::omnitool::system_auto::ConfirmResult::Execute) {
                    execAction();
                }
            });
    });
}

// ── PerfGuard（提交内存取证 + 任务栏左端性能悬浮条）──────────────────────────

void OmniSuiteHost::syncDesktopWidgetState() {
    auto& cfg = ConfigManager::instance();
    ::omnitool::perf::TaskbarPerfBar::Config barCfg;
    barCfg.show_perf = m_perfEnabled.load() && cfg.get<bool>("/omni/perfGuard/showWidget", false);
    barCfg.show_battery_pills = m_batteryEnabled.load() && cfg.get<bool>("/omni/batteryHub/showDesktopWidget", true);
    barCfg.locked = cfg.get<bool>("/omni/perfGuard/widgetLocked", false);
    barCfg.dock_mode = cfg.get<std::string>("/omni/perfGuard/dockMode", "topRight");
    if (barCfg.dock_mode != "topRight" && barCfg.dock_mode != "custom") {
        barCfg.dock_mode = "topRight";
    }
    barCfg.monitor_index = (std::max)(0, cfg.get<int>("/omni/perfGuard/monitorIndex", 0));
    barCfg.x = cfg.get<int>("/omni/perfGuard/widgetX", -1);
    barCfg.y = cfg.get<int>("/omni/perfGuard/widgetY", -1);

    MainThreadDispatcher::instance().post([this, barCfg]() {
        if (m_shuttingDown.load()) return;
        if (barCfg.show_perf || barCfg.show_battery_pills) {
            if (!m_perfBar.hwnd()) {
                ::omnitool::perf::TaskbarPerfBar::Callbacks cbs;
                cbs.onClickPerf = [this]() {
                    tools3000::ui::SettingsWindow::instance().show(m_hInstance);
                    tools3000::ui::SettingsWindow::instance().navigateTo("#/perf_guard");
                };
                cbs.onClickBattery = [this](POINT) {
                    tools3000::ui::SettingsWindow::instance().show(m_hInstance);
                    tools3000::ui::SettingsWindow::instance().navigateTo("#/battery_hub");
                };
                cbs.onLayoutChanged = [](const std::string& dockMode, int monitorIndex, int x, int y) {
                    auto& c = ConfigManager::instance();
                    c.set("/omni/perfGuard/dockMode", dockMode);
                    c.set("/omni/perfGuard/monitorIndex", monitorIndex);
                    c.set("/omni/perfGuard/widgetX", x);
                    c.set("/omni/perfGuard/widgetY", y);
                };
                cbs.onLockToggled = [](bool locked) {
                    ConfigManager::instance().set("/omni/perfGuard/widgetLocked", locked);
                };
                cbs.onRefreshBattery = [this]() {
                    m_batteryScanRequested.store(true);
                };
                cbs.onHideRequested = [this]() {
                    ConfigManager::instance().set("/omni/perfGuard/showWidget", false);
                    ConfigManager::instance().set("/omni/batteryHub/showDesktopWidget", false);
                    syncDesktopWidgetState();
                };
                m_perfBar.create(barCfg, std::move(cbs));
            } else {
                m_perfBar.updateConfig(barCfg);
            }
        } else {
            // 必须先通过 updateConfig 同步清空 show_perf/show_battery_pills 再销毁，
            // 防止后续电池轮询回调 updateBatteries() 读取到陈旧配置重新把卡片拉起
            m_perfBar.updateConfig(barCfg);
        }
    });
}

void OmniSuiteHost::applyPerfGuardState() {
    syncDesktopWidgetState();
    if (m_perfEnabled.load()) {
        startPerfWorker();
    } else {
        stopPerfWorker();
    }
}

void OmniSuiteHost::startPerfWorker() {
    if (m_perfWorkerRunning.exchange(true)) return;
    m_perfWorker = std::thread(&OmniSuiteHost::perfWorkerLoop, this);
}

void OmniSuiteHost::stopPerfWorker() {
    if (!m_perfWorkerRunning.exchange(false)) return;
    if (m_perfWorker.joinable()) m_perfWorker.join();
}

void OmniSuiteHost::perfWorkerLoop() {
    int keepDays = ConfigManager::instance().get<int>("/omni/perfGuard/historyKeepDays", 14);
    ::omnitool::perf::PerfSampler::pruneOldFiles(perfDir().wstring(), keepDays);

    while (m_perfWorkerRunning.load()) {
        ::omnitool::perf::PerfSample sample;
        if (m_perfSampler.sampleOnce(sample)) {
            {
                std::lock_guard<std::mutex> lk(m_perfMutex);
                m_lastPerfSample = sample;
                m_hasPerfSample = true;
                m_perfHistory.push_back(sample);
                if (m_perfHistory.size() > 720) m_perfHistory.pop_front();
            }
            ::omnitool::perf::PerfSampler::appendHistoryCsv(perfDir().wstring(), sample);

            MainThreadDispatcher::instance().post([this, sample]() {
                if (!m_shuttingDown.load()) {
                    const uint64_t physUsedMb = sample.physical_total_bytes >= sample.physical_avail_bytes
                        ? (sample.physical_total_bytes - sample.physical_avail_bytes) / 1048576
                        : 0;
                    m_perfBar.updateMetrics(
                        sample.physicalPercent(), sample.commitPercent(), sample.cpu_percent,
                        physUsedMb, sample.physical_total_bytes / 1048576,
                        sample.commit_used_bytes / 1048576, sample.commit_limit_bytes / 1048576,
                        sample.process_count);
                }
            });

            // 提交内存阈值取证与告警
            auto& cfg = ConfigManager::instance();
            int snapPct = cfg.get<int>("/omni/perfGuard/snapshotPercent", 75);
            int alertPct = cfg.get<int>("/omni/perfGuard/alertPercent", 90);
            int snapCoolMin = (std::max)(1, cfg.get<int>("/omni/perfGuard/snapshotCooldownMinutes", 5));
            int alertCoolMin = (std::max)(1, cfg.get<int>("/omni/perfGuard/alertCooldownMinutes", 10));
            auto now = std::chrono::steady_clock::now();

            if (sample.commitPercent() >= snapPct &&
                (m_lastSnapAt.time_since_epoch().count() == 0 ||
                 now - m_lastSnapAt >= std::chrono::minutes(snapCoolMin))) {
                m_lastSnapAt = now;
                auto top = ::omnitool::perf::PerfSampler::captureTopProcesses(25);
                std::wstring outPath;
                if (::omnitool::perf::PerfSampler::writeProcessSnapshotFile(perfDir().wstring(), sample, top, outPath)) {
                    LOG_WARN("[OmniSuite][PerfGuard] Commit memory reached {:.1f}%, saved process forensic snapshot: {}",
                             sample.commitPercent(), wideToUtf8(outPath));
                }
            }
            if (sample.commitPercent() >= alertPct &&
                (m_lastAlertAt.time_since_epoch().count() == 0 ||
                 now - m_lastAlertAt >= std::chrono::minutes(alertCoolMin))) {
                m_lastAlertAt = now;
                char msgBuf[160] = {};
                std::snprintf(msgBuf, sizeof(msgBuf), "提交内存占用已达 %.1f%%（物理内存 %.1f%%），已自动保存进程取证快照。",
                              sample.commitPercent(), sample.physicalPercent());
                std::wstring wMsg = utf8ToWide(msgBuf);
                MainThreadDispatcher::instance().post([wMsg]() {
                    tools3000::tray::TrayIcon::instance().showNotification(L"内存告急", wMsg, NIIF_WARNING, 5000);
                });
            }

            MessageBridge::instance().pushEvent("omni.perf.sample", {
                {"cpuPercent", std::round(sample.cpu_percent * 10.0) / 10.0},
                {"physicalPercent", std::round(sample.physicalPercent() * 10.0) / 10.0},
                {"commitPercent", std::round(sample.commitPercent() * 10.0) / 10.0},
                {"commitUsedMb", sample.commit_used_bytes / 1048576},
                {"commitLimitMb", sample.commit_limit_bytes / 1048576},
                {"processCount", sample.process_count},
                {"handleCount", sample.handle_count},
                {"timestampMs", sample.timestamp_ms}
            });
        }

        int sec = (std::max)(2, ConfigManager::instance().get<int>("/omni/perfGuard/sampleSeconds", 5));
        for (int i = 0; i < sec * 10 && m_perfWorkerRunning.load(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }
}

// ── QuickHide（老板键隐匿 + 静音/暂停 + 等比缩小）────────────────────────────

void OmniSuiteHost::applyQuickHideState() {
    auto& cfg = ConfigManager::instance();
    bool enabled = m_quickHideEnabled.load();
    if (!enabled) {
        stopQuickHideWatcher();
        unregisterQuickHideHotkeys();
        m_quickHide.reset();
        return;
    }

    if (!m_quickHide) {
        m_quickHide = std::make_unique<::omnitool::quickhide::QuickHideEngine>(quickHideDir().wstring());
    }

    ::omnitool::quickhide::QuickHideConfig qCfg;
    qCfg.enabled = true;
    qCfg.list_mode = cfg.get<std::string>("/omni/quickHide/listMode", "process");
    qCfg.show_background_procs = cfg.get<bool>("/omni/quickHide/showBackgroundProcs", false);
    qCfg.hide_taskbar_when_scaled = cfg.get<bool>("/omni/quickHide/hideTaskbarWhenScaled", false);
    qCfg.processes = cfg.get<std::vector<std::string>>("/omni/quickHide/processes", std::vector<std::string>{});
    qCfg.process_keywords = cfg.get<std::vector<std::string>>("/omni/quickHide/processKeywords", std::vector<std::string>{});
    qCfg.process_exclusions = cfg.get<std::vector<std::string>>("/omni/quickHide/processExclusions", std::vector<std::string>{});
    qCfg.extra_classes = cfg.get<std::vector<std::string>>("/omni/quickHide/extraClasses", std::vector<std::string>{"dnf_wnd_chat"});
    qCfg.hide_hotkey = cfg.get<std::string>("/omni/quickHide/hideHotkey", "");
    qCfg.show_hotkey = cfg.get<std::string>("/omni/quickHide/showHotkey", "");
    qCfg.scale_hotkey = cfg.get<std::string>("/omni/quickHide/scaleHotkey", "");
    qCfg.watch_interval_ms = cfg.get<int>("/omni/quickHide/watchIntervalMs", 500);
    qCfg.restore_on_exit = cfg.get<bool>("/omni/quickHide/restoreOnExit", true);
    qCfg.mute_on_hide = cfg.get<bool>("/omni/quickHide/muteOnHide", false);
    qCfg.suspend_on_hide = cfg.get<bool>("/omni/quickHide/suspendOnHide", false);

    json scaleObj = cfg.get<json>("/omni/quickHide/scale", json::object());
    if (scaleObj.is_object()) {
        for (auto it = scaleObj.begin(); it != scaleObj.end(); ++it) {
            if (it.value().is_number_integer()) {
                qCfg.scale_percent[it.key()] = std::clamp(it.value().get<int>(), 25, 100);
            }
        }
    }

    m_quickHide->updateConfig(qCfg);
    registerQuickHideHotkeys();
    startQuickHideWatcher();
}

void OmniSuiteHost::registerQuickHideHotkeys() {
    unregisterQuickHideHotkeys();
    if (!m_quickHide) return;
    auto qCfg = m_quickHide->config();
    auto& hk = HotkeyManager::instance();

    if (auto def = HotkeyDef::fromString(qCfg.hide_hotkey)) {
        hk.registerHotkey(kHkQuickHide, *def, [this]() {
            if (m_quickHide) {
                int n = m_quickHide->hideTargets();
                MessageBridge::instance().pushEvent("omni.quickHide.changed",
                    {{"active", m_quickHide->isHiddenActive()}, {"hiddenCount", m_quickHide->hiddenCount()}, {"lastCount", n}});
            }
        });
    }
    if (auto def = HotkeyDef::fromString(qCfg.show_hotkey)) {
        hk.registerHotkey(kHkQuickShow, *def, [this]() {
            if (m_quickHide) {
                int n = m_quickHide->restoreAll();
                MessageBridge::instance().pushEvent("omni.quickHide.changed",
                    {{"active", m_quickHide->isHiddenActive()}, {"hiddenCount", m_quickHide->hiddenCount()}, {"lastCount", n}});
            }
        });
    }
    if (auto def = HotkeyDef::fromString(qCfg.scale_hotkey)) {
        hk.registerHotkey(kHkQuickScale, *def, [this]() {
            if (m_quickHide) m_quickHide->applyScaleToTargets();
        });
    }
}

void OmniSuiteHost::unregisterQuickHideHotkeys() {
    auto& hk = HotkeyManager::instance();
    hk.unregisterHotkey(kHkQuickHide);
    hk.unregisterHotkey(kHkQuickShow);
    hk.unregisterHotkey(kHkQuickScale);
}

void OmniSuiteHost::startQuickHideWatcher() {
    if (m_qhWatcherRunning.exchange(true)) return;
    m_qhWatcher = std::thread(&OmniSuiteHost::quickHideWatcherLoop, this);
}

void OmniSuiteHost::stopQuickHideWatcher() {
    if (!m_qhWatcherRunning.exchange(false)) return;
    if (m_qhWatcher.joinable()) m_qhWatcher.join();
}

void OmniSuiteHost::quickHideWatcherLoop() {
    while (m_qhWatcherRunning.load()) {
        int interval = 500;
        if (m_quickHide) {
            interval = (std::max)(150, m_quickHide->config().watch_interval_ms);
            if (m_quickHide->isHiddenActive()) {
                m_quickHide->watchTick();
            }
        }
        int slices = (std::max)(1, interval / 100);
        for (int i = 0; i < slices && m_qhWatcherRunning.load(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }
}

// ── ScreenMagnifier（中键放大镜）─────────────────────────────────────────────

void OmniSuiteHost::applyMagnifierState() {
    auto& cfg = ConfigManager::instance();
    ::omnitool::magnifier::MagnifierConfig mCfg;
    mCfg.enabled = m_magnifierEnabled.load();
    mCfg.zoom_factor = static_cast<float>(cfg.get<double>("/omni/magnifier/zoomFactor", 2.0));
    mCfg.lens_width = cfg.get<int>("/omni/magnifier/lensWidth", 360);
    mCfg.lens_height = cfg.get<int>("/omni/magnifier/lensHeight", 240);
    mCfg.trigger_on_middle_mouse = cfg.get<bool>("/omni/magnifier/triggerOnMiddleMouse", true);

    MainThreadDispatcher::instance().post([this, mCfg]() {
        if (m_shuttingDown.load()) return;
        m_magnifier.updateConfig(mCfg);
        if (!mCfg.enabled) m_magnifier.shutdown();
    });
}

// ── WebView2 IPC 桥接方法注册 ────────────────────────────────────────────────

void OmniSuiteHost::registerRpcHandlers() {
    auto& bridge = MessageBridge::instance();

    // 0. 供功能模块页列出融合模块与热开关
    bridge.registerHostHandler("omni.listModules", [this](const json&) {
        return buildBuiltinModuleStatuses();
    });
    bridge.registerHostHandler("omni.setModuleEnabled", [this](const json& p) {
        std::string id = p.value("id", "");
        bool enabled = p.value("enabled", true);
        bool ok = setModuleEnabled(id, enabled);
        if (ok) {
            MessageBridge::instance().pushEvent("plugins:changed", {{"id", id}, {"enabled", enabled}});
        }
        return json{{"success", ok}, {"restartRequired", false}};
    });

    bridge.registerHostHandler("omni.feedback.getState", [this](const json&) {
        return feedbackState();
    });
    bridge.registerHostHandler("omni.feedback.setSettings", [this](const json& p) {
        json patch;
        for (const char* id : {"desktop_pet", "mouse_sound", "keyboard_sound"}) {
            if (p.contains(id)) patch["plugins"][id]["enabled"] = p.at(id).get<bool>();
        }
        for (const char* field : {"petScale", "mouseVolume", "keyboardVolume"}) {
            if (!p.contains(field) || !p.at(field).is_number_integer()) continue;
            const bool scale = std::string_view(field) == "petScale";
            patch["omni"]["feedback"][field] = std::clamp(p.at(field).get<int>(), scale ? 50 : 0, scale ? 200 : 100);
        }
        if (!patch.empty() && ConfigManager::instance().mergePatch(patch, "/omni/feedback")) {
            applyFeedbackState();
            if (patch.contains("plugins")) {
                for (const auto& [id, settings] : patch.at("plugins").items()) {
                    MessageBridge::instance().pushEvent("plugins:changed", {{"id", id}, {"enabled", settings.at("enabled")}});
                }
            }
        }
        return feedbackState();
    });

    // 1. Flyout 总控摘要
    bridge.registerHostHandler("omni.flyout.getSummary", [this](const json&) {
        return buildFlyoutSummary();
    });

    // 2. BatteryHub RPC
    bridge.registerHostHandler("omni.battery.getState", [this](const json&) {
        auto& cfg = ConfigManager::instance();
        json devs = json::array();
        {
            std::lock_guard<std::mutex> lk(m_batteryMutex);
            devs = m_lastBatteries;
        }
        return json{
            {"enabled", m_batteryEnabled.load()},
            {"dllReady", m_fnScan != nullptr},
            {"trayMode", cfg.get<std::string>("/omni/batteryHub/trayMode", "perDevice")},
            {"showTrayIcons", cfg.get<bool>("/omni/batteryHub/showTrayIcons", false)},
            {"showDesktopWidget", cfg.get<bool>("/omni/batteryHub/showDesktopWidget", true)},
            {"showDeviceType", cfg.get<bool>("/omni/batteryHub/showDeviceType", true)},
            {"includeLaptopBattery", cfg.get<bool>("/omni/batteryHub/includeLaptopBattery", true)},
            {"includeBleGatt", cfg.get<bool>("/omni/batteryHub/includeBleGatt", true)},
            {"pollSeconds", cfg.get<int>("/omni/batteryHub/pollSeconds", 30)},
            {"lowBatteryNotify", cfg.get<bool>("/omni/batteryHub/lowBatteryNotify", true)},
            {"lowBatteryThreshold", cfg.get<int>("/omni/batteryHub/lowBatteryThreshold", 20)},
            {"devices", devs}
        };
    });
    bridge.registerAsyncHostHandler("omni.battery.scanNow", [this](const json&) {
        return json{{"success", true}, {"devices", runBatteryScanOnce()}};
    });
    bridge.registerAsyncHostHandler("omni.battery.inspectHid", [this](const json&) {
        return json{{"success", true}, {"items", runHidInspectOnce()}};
    });
    bridge.registerHostHandler("omni.battery.setSettings", [this](const json& p) {
        auto& cfg = ConfigManager::instance();
        if (p.contains("enabled")) {
            bool en = p["enabled"].get<bool>();
            cfg.set("/plugins/battery_hub/enabled", en);
            cfg.set("/omni/batteryHub/enabled", en);
            m_batteryEnabled.store(en);
        }
        if (p.contains("trayMode")) cfg.set("/omni/batteryHub/trayMode", p["trayMode"].get<std::string>());
        if (p.contains("showTrayIcons")) cfg.set("/omni/batteryHub/showTrayIcons", p["showTrayIcons"].get<bool>());
        if (p.contains("showDesktopWidget")) cfg.set("/omni/batteryHub/showDesktopWidget", p["showDesktopWidget"].get<bool>());
        if (p.contains("showDeviceType")) cfg.set("/omni/batteryHub/showDeviceType", p["showDeviceType"].get<bool>());
        if (p.contains("includeLaptopBattery")) cfg.set("/omni/batteryHub/includeLaptopBattery", p["includeLaptopBattery"].get<bool>());
        if (p.contains("includeBleGatt")) cfg.set("/omni/batteryHub/includeBleGatt", p["includeBleGatt"].get<bool>());
        if (p.contains("pollSeconds")) cfg.set("/omni/batteryHub/pollSeconds", std::clamp(p["pollSeconds"].get<int>(), 10, 600));
        if (p.contains("lowBatteryNotify")) cfg.set("/omni/batteryHub/lowBatteryNotify", p["lowBatteryNotify"].get<bool>());
        if (p.contains("lowBatteryThreshold")) cfg.set("/omni/batteryHub/lowBatteryThreshold", std::clamp(p["lowBatteryThreshold"].get<int>(), 5, 50));
        applyBatteryHubState();
        return json{{"success", true}};
    });

    // 3. SystemAuto RPC
    bridge.registerHostHandler("omni.systemAuto.getState", [this](const json&) {
        auto& cfg = ConfigManager::instance();
        std::string morningFile = cfg.get<std::string>("/omni/systemAuto/morningRule/snapshotFile", "morning.dsc");
        std::string nightFile = cfg.get<std::string>("/omni/systemAuto/nightRule/snapshotFile", "night.dsc");
        return json{
            {"enabled", m_systemAutoEnabled.load()},
            {"currentLayout", ::omnitool::system_auto::DisplayCcdEngine::describeCurrentLayout()},
            {"wiredConnected", ::omnitool::system_auto::WifiFailoverEngine::isWiredConnected()},
            {"currentWifiSsid", ::omnitool::system_auto::WifiFailoverEngine::getConnectedWifiSsid()},
            {"morningRule", {
                {"name", cfg.get<std::string>("/omni/systemAuto/morningRule/name", "早上布局")},
                {"time", cfg.get<std::string>("/omni/systemAuto/morningRule/time", "08:00")},
                {"snapshotFile", morningFile},
                {"hasSnapshot", std::filesystem::exists(snapshotsDir() / utf8ToWide(morningFile))},
                {"enabled", cfg.get<bool>("/omni/systemAuto/morningRule/enabled", true)},
                {"weekdays", cfg.get<json>("/omni/systemAuto/morningRule/weekdays", json::array({0,1,2,3,4,5,6}))}
            }},
            {"nightRule", {
                {"name", cfg.get<std::string>("/omni/systemAuto/nightRule/name", "晚间布局")},
                {"time", cfg.get<std::string>("/omni/systemAuto/nightRule/time", "18:00")},
                {"snapshotFile", nightFile},
                {"hasSnapshot", std::filesystem::exists(snapshotsDir() / utf8ToWide(nightFile))},
                {"enabled", cfg.get<bool>("/omni/systemAuto/nightRule/enabled", true)},
                {"weekdays", cfg.get<json>("/omni/systemAuto/nightRule/weekdays", json::array({0,1,2,3,4,5,6}))}
            }},
            {"network", {
                {"enabled", cfg.get<bool>("/omni/systemAuto/network/enabled", true)},
                {"ssid", cfg.get<std::string>("/omni/systemAuto/network/ssid", "SHJY")},
                {"pollSeconds", cfg.get<int>("/omni/systemAuto/network/pollSeconds", 60)},
                {"watchNoInternet", cfg.get<bool>("/omni/systemAuto/network/watchNoInternet", true)},
                {"failThreshold", cfg.get<int>("/omni/systemAuto/network/failThreshold", 3)},
                {"pingHost", cfg.get<std::string>("/omni/systemAuto/network/pingHost", "223.5.5.5")},
                {"cooldownMinutes", cfg.get<int>("/omni/systemAuto/network/cooldownMinutes", 5)}
            }},
            {"popup", {
                {"position", cfg.get<int>("/omni/systemAuto/popup/position", 0)},
                {"confirmSeconds", cfg.get<int>("/omni/systemAuto/popup/confirmSeconds", 5)},
                {"skipConfirm", cfg.get<bool>("/omni/systemAuto/popup/skipConfirm", false)}
            }}
        };
    });
    bridge.registerHostHandler("omni.systemAuto.saveSnapshot", [this](const json& p) {
        std::string file = p.value("snapshotFile", "morning.dsc");
        std::string err;
        bool ok = ::omnitool::system_auto::DisplayCcdEngine::saveSnapshot((snapshotsDir() / utf8ToWide(file)).wstring(), err);
        return json{{"success", ok}, {"error", err}};
    });
    bridge.registerAsyncHostHandler("omni.systemAuto.applySnapshot", [this](const json& p) {
        std::string file = p.value("snapshotFile", "morning.dsc");
        std::string err;
        bool ok = applyDisplaySnapshotByName(file, err);
        return json{{"success", ok}, {"error", err}};
    });
    bridge.registerHostHandler("omni.systemAuto.setSettings", [this](const json& p) {
        auto& cfg = ConfigManager::instance();
        if (p.contains("enabled")) {
            bool en = p["enabled"].get<bool>();
            cfg.set("/plugins/system_auto/enabled", en);
            cfg.set("/omni/systemAuto/enabled", en);
            m_systemAutoEnabled.store(en);
        }
        if (p.contains("morningRule")) cfg.mergePatch(json{{"omni", {{"systemAuto", {{"morningRule", p["morningRule"]}}}}}});
        if (p.contains("nightRule")) cfg.mergePatch(json{{"omni", {{"systemAuto", {{"nightRule", p["nightRule"]}}}}}});
        if (p.contains("network")) cfg.mergePatch(json{{"omni", {{"systemAuto", {{"network", p["network"]}}}}}});
        if (p.contains("popup")) cfg.mergePatch(json{{"omni", {{"systemAuto", {{"popup", p["popup"]}}}}}});
        applySystemAutoState();
        return json{{"success", true}};
    });

    // 4. PerfGuard RPC
    bridge.registerHostHandler("omni.perfGuard.getState", [this](const json&) {
        auto& cfg = ConfigManager::instance();
        json hist = json::array();
        json latest = json::object();
        {
            std::lock_guard<std::mutex> lk(m_perfMutex);
            if (m_hasPerfSample) {
                latest = {
                    {"cpuPercent", std::round(m_lastPerfSample.cpu_percent * 10.0) / 10.0},
                    {"physicalPercent", std::round(m_lastPerfSample.physicalPercent() * 10.0) / 10.0},
                    {"commitPercent", std::round(m_lastPerfSample.commitPercent() * 10.0) / 10.0},
                    {"commitUsedMb", m_lastPerfSample.commit_used_bytes / 1048576},
                    {"commitLimitMb", m_lastPerfSample.commit_limit_bytes / 1048576},
                    {"physicalUsedMb", (m_lastPerfSample.physical_total_bytes - m_lastPerfSample.physical_avail_bytes) / 1048576},
                    {"physicalTotalMb", m_lastPerfSample.physical_total_bytes / 1048576},
                    {"processCount", m_lastPerfSample.process_count},
                    {"handleCount", m_lastPerfSample.handle_count}
                };
            }
            size_t start = m_perfHistory.size() > 60 ? m_perfHistory.size() - 60 : 0;
            for (size_t i = start; i < m_perfHistory.size(); ++i) {
                const auto& s = m_perfHistory[i];
                hist.push_back({
                    {"t", s.timestamp_ms},
                    {"cpu", std::round(s.cpu_percent * 10.0) / 10.0},
                    {"phys", std::round(s.physicalPercent() * 10.0) / 10.0},
                    {"commit", std::round(s.commitPercent() * 10.0) / 10.0}
                });
            }
        }
        return json{
            {"enabled", m_perfEnabled.load()},
            {"showWidget", cfg.get<bool>("/omni/perfGuard/showWidget", false)},
            {"widgetLocked", cfg.get<bool>("/omni/perfGuard/widgetLocked", false)},
            {"dockMode", cfg.get<std::string>("/omni/perfGuard/dockMode", "topRight")},
            {"monitorIndex", cfg.get<int>("/omni/perfGuard/monitorIndex", 0)},
            {"sampleSeconds", cfg.get<int>("/omni/perfGuard/sampleSeconds", 5)},
            {"snapshotPercent", cfg.get<int>("/omni/perfGuard/snapshotPercent", 75)},
            {"alertPercent", cfg.get<int>("/omni/perfGuard/alertPercent", 90)},
            {"historyKeepDays", cfg.get<int>("/omni/perfGuard/historyKeepDays", 14)},
            {"perfDir", wideToUtf8(perfDir().wstring())},
            {"latest", latest},
            {"history", hist}
        };
    });
    bridge.registerAsyncHostHandler("omni.perfGuard.captureSnapshot", [this](const json&) {
        ::omnitool::perf::PerfSample s;
        m_perfSampler.sampleOnce(s);
        auto top = ::omnitool::perf::PerfSampler::captureTopProcesses(25);
        std::wstring path;
        bool ok = ::omnitool::perf::PerfSampler::writeProcessSnapshotFile(perfDir().wstring(), s, top, path);
        json arr = json::array();
        for (size_t i = 0; i < (std::min)(top.size(), size_t(15)); ++i) {
            arr.push_back({
                {"pid", top[i].pid},
                {"name", top[i].name},
                {"commitMb", top[i].private_commit_bytes / 1048576},
                {"workingSetMb", top[i].working_set_bytes / 1048576},
                {"handles", top[i].handle_count}
            });
        }
        return json{{"success", ok}, {"filePath", wideToUtf8(path)}, {"topProcesses", arr}};
    });
    bridge.registerHostHandler("omni.perfGuard.openDir", [this](const json&) {
        ShellExecuteW(nullptr, L"open", perfDir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return json{{"success", true}};
    });
    bridge.registerHostHandler("omni.perfGuard.resetWidgetPos", [this](const json&) {
        ConfigManager::instance().set("/omni/perfGuard/dockMode", std::string("topRight"));
        ConfigManager::instance().set("/omni/perfGuard/monitorIndex", 0);
        ConfigManager::instance().set("/omni/perfGuard/widgetX", -1);
        ConfigManager::instance().set("/omni/perfGuard/widgetY", -1);
        syncDesktopWidgetState();
        return json{{"success", true}};
    });
    bridge.registerHostHandler("omni.perfGuard.setSettings", [this](const json& p) {
        auto& cfg = ConfigManager::instance();
        if (p.contains("enabled")) {
            bool en = p["enabled"].get<bool>();
            cfg.set("/plugins/perf_guard/enabled", en);
            cfg.set("/omni/perfGuard/enabled", en);
            m_perfEnabled.store(en);
        }
        if (p.contains("showWidget")) cfg.set("/omni/perfGuard/showWidget", p["showWidget"].get<bool>());
        if (p.contains("widgetLocked")) cfg.set("/omni/perfGuard/widgetLocked", p["widgetLocked"].get<bool>());
        if (p.contains("monitorIndex") && p["monitorIndex"].is_number_integer()) {
            cfg.set("/omni/perfGuard/monitorIndex", (std::max)(0, p["monitorIndex"].get<int>()));
            cfg.set("/omni/perfGuard/dockMode", std::string("topRight"));
            cfg.set("/omni/perfGuard/widgetX", -1);
            cfg.set("/omni/perfGuard/widgetY", -1);
        }
        if (p.contains("dockMode") && p["dockMode"].is_string()) {
            std::string dm = p["dockMode"].get<std::string>();
            if (dm == "topRight" || dm == "custom") {
                cfg.set("/omni/perfGuard/dockMode", dm);
                if (dm == "topRight") {
                    cfg.set("/omni/perfGuard/widgetX", -1);
                    cfg.set("/omni/perfGuard/widgetY", -1);
                }
            }
        }
        if (p.contains("sampleSeconds")) cfg.set("/omni/perfGuard/sampleSeconds", std::clamp(p["sampleSeconds"].get<int>(), 2, 60));
        if (p.contains("snapshotPercent")) cfg.set("/omni/perfGuard/snapshotPercent", std::clamp(p["snapshotPercent"].get<int>(), 40, 98));
        if (p.contains("alertPercent")) cfg.set("/omni/perfGuard/alertPercent", std::clamp(p["alertPercent"].get<int>(), 50, 99));
        if (p.contains("historyKeepDays")) cfg.set("/omni/perfGuard/historyKeepDays", std::clamp(p["historyKeepDays"].get<int>(), 1, 90));
        applyPerfGuardState();
        return json{{"success", true}};
    });

    // 5. QuickHide RPC（完整覆盖原版进程模式 / 窗口模式 / 右键默认进程 / 缩放与后台过滤）
    bridge.registerHostHandler("omni.quickHide.getState", [this](const json&) {
        auto& cfg = ConfigManager::instance();
        return json{
            {"enabled", m_quickHideEnabled.load()},
            {"active", m_quickHide ? m_quickHide->isHiddenActive() : false},
            {"hiddenCount", m_quickHide ? m_quickHide->hiddenCount() : 0},
            {"listMode", cfg.get<std::string>("/omni/quickHide/listMode", "process")},
            {"showBackgroundProcs", cfg.get<bool>("/omni/quickHide/showBackgroundProcs", false)},
            {"hideTaskbarWhenScaled", cfg.get<bool>("/omni/quickHide/hideTaskbarWhenScaled", false)},
            {"processes", cfg.get<std::vector<std::string>>("/omni/quickHide/processes", std::vector<std::string>{})},
            {"processKeywords", cfg.get<std::vector<std::string>>("/omni/quickHide/processKeywords", std::vector<std::string>{})},
            {"processExclusions", cfg.get<std::vector<std::string>>("/omni/quickHide/processExclusions", std::vector<std::string>{})},
            {"extraClasses", cfg.get<std::vector<std::string>>("/omni/quickHide/extraClasses", std::vector<std::string>{"dnf_wnd_chat"})},
            {"scale", cfg.get<json>("/omni/quickHide/scale", json::object())},
            {"hideHotkey", cfg.get<std::string>("/omni/quickHide/hideHotkey", "")},
            {"showHotkey", cfg.get<std::string>("/omni/quickHide/showHotkey", "")},
            {"scaleHotkey", cfg.get<std::string>("/omni/quickHide/scaleHotkey", "")},
            {"muteOnHide", cfg.get<bool>("/omni/quickHide/muteOnHide", false)},
            {"suspendOnHide", cfg.get<bool>("/omni/quickHide/suspendOnHide", false)},
            {"restoreOnExit", cfg.get<bool>("/omni/quickHide/restoreOnExit", true)},
            {"watchIntervalMs", cfg.get<int>("/omni/quickHide/watchIntervalMs", 500)},
            {"importedFrom", cfg.get<std::string>("/omni/quickHide/importedFrom", "")}
        };
    });
    bridge.registerHostHandler("omni.quickHide.importLegacyIni", [this](const json&) {
        std::string summary;
        bool ok = importLegacyQuickHideIni(&summary);
        if (ok) applyQuickHideState();
        return json{{"success", ok}, {"source", summary}};
    });
    bridge.registerHostHandler("omni.quickHide.listProcesses", [this](const json&) {
        json arr = json::array();
        if (m_quickHide) {
            for (const auto& item : m_quickHide->listRunningProcesses()) {
                arr.push_back({
                    {"normName", item.norm_name},
                    {"displayName", item.display_name},
                    {"windowTitle", item.window_title},
                    {"exePath", item.exe_path},
                    {"windowCount", item.window_count},
                    {"scalePercent", item.scale_percent},
                    {"isDefault", item.is_default},
                    {"matchedByKeyword", item.matched_by_keyword},
                    {"hidden", item.hidden},
                    {"checked", item.checked}
                });
            }
        }
        return json{{"success", true}, {"items", arr}};
    });
    bridge.registerHostHandler("omni.quickHide.listWindows", [this](const json&) {
        json arr = json::array();
        if (m_quickHide) {
            for (const auto& item : m_quickHide->listRunningWindows()) {
                arr.push_back({
                    {"hwnd", std::to_string(item.hwnd)},
                    {"pid", item.pid},
                    {"normName", item.norm_name},
                    {"displayName", item.display_name},
                    {"windowTitle", item.window_title},
                    {"exePath", item.exe_path},
                    {"scalePercent", item.scale_percent},
                    {"isDefault", item.is_default_process},
                    {"hidden", item.hidden},
                    {"checked", item.checked}
                });
            }
        }
        return json{{"success", true}, {"items", arr}};
    });
    bridge.registerHostHandler("omni.quickHide.toggleWindowCheck", [this](const json& p) {
        if (m_quickHide && p.contains("hwnd") && p["hwnd"].is_string()) {
            try {
                HWND hwnd = reinterpret_cast<HWND>(std::stoull(p["hwnd"].get<std::string>()));
                m_quickHide->setWindowChecked(hwnd, p.value("checked", true));
            } catch (...) {}
        }
        return json{{"success", true}};
    });
    bridge.registerHostHandler("omni.quickHide.addDefaultProcess", [this](const json& p) {
        auto& cfg = ConfigManager::instance();
        std::string norm = ::omnitool::quickhide::QuickHideEngine::normalizeProcName(p.value("procName", ""));
        if (norm.empty()) return json{{"success", false}};
        auto procs = cfg.get<std::vector<std::string>>("/omni/quickHide/processes", {});
        if (std::find(procs.begin(), procs.end(), norm) == procs.end()) {
            procs.push_back(norm);
            cfg.set("/omni/quickHide/processes", procs);
        }
        auto excl = cfg.get<std::vector<std::string>>("/omni/quickHide/processExclusions", {});
        excl.erase(std::remove(excl.begin(), excl.end(), norm), excl.end());
        cfg.set("/omni/quickHide/processExclusions", excl);
        applyQuickHideState();
        return json{{"success", true}, {"procName", norm}};
    });
    bridge.registerHostHandler("omni.quickHide.removeDefaultProcess", [this](const json& p) {
        auto& cfg = ConfigManager::instance();
        std::string norm = ::omnitool::quickhide::QuickHideEngine::normalizeProcName(p.value("procName", ""));
        if (norm.empty()) return json{{"success", false}};
        auto procs = cfg.get<std::vector<std::string>>("/omni/quickHide/processes", {});
        procs.erase(std::remove_if(procs.begin(), procs.end(), [&](const std::string& x) {
            return ::omnitool::quickhide::QuickHideEngine::normalizeProcName(x) == norm;
        }), procs.end());
        cfg.set("/omni/quickHide/processes", procs);
        applyQuickHideState();
        return json{{"success", true}};
    });
    bridge.registerHostHandler("omni.quickHide.hideSingle", [this](const json& p) {
        int n = 0;
        if (m_quickHide) {
            if (p.contains("hwnd") && p["hwnd"].is_string() && !p["hwnd"].get<std::string>().empty()) {
                try {
                    HWND hwnd = reinterpret_cast<HWND>(std::stoull(p["hwnd"].get<std::string>()));
                    n = m_quickHide->hideSingleWindow(hwnd);
                } catch (...) {}
            } else if (p.contains("procName") && p["procName"].is_string()) {
                n = m_quickHide->hideSingleProcess(p["procName"].get<std::string>());
            }
        }
        return json{{"success", true}, {"count", n}, {"hiddenCount", m_quickHide ? m_quickHide->hiddenCount() : 0}};
    });
    bridge.registerHostHandler("omni.quickHide.restoreSingle", [this](const json& p) {
        int n = 0;
        if (m_quickHide) {
            if (p.contains("hwnd") && p["hwnd"].is_string() && !p["hwnd"].get<std::string>().empty()) {
                try {
                    HWND hwnd = reinterpret_cast<HWND>(std::stoull(p["hwnd"].get<std::string>()));
                    n = m_quickHide->restoreSingleWindow(hwnd);
                } catch (...) {}
            } else if (p.contains("procName") && p["procName"].is_string()) {
                n = m_quickHide->restoreSingleProcess(p["procName"].get<std::string>());
            }
        }
        return json{{"success", true}, {"count", n}, {"hiddenCount", m_quickHide ? m_quickHide->hiddenCount() : 0}};
    });
    bridge.registerHostHandler("omni.quickHide.scaleSingle", [this](const json& p) {
        int pct = std::clamp(p.value("percent", 100), 25, 100);
        std::string norm = ::omnitool::quickhide::QuickHideEngine::normalizeProcName(p.value("procName", ""));
        if (!norm.empty()) {
            auto& cfg = ConfigManager::instance();
            json scaleObj = cfg.get<json>("/omni/quickHide/scale", json::object());
            if (!scaleObj.is_object()) scaleObj = json::object();
            if (pct == 100) scaleObj.erase(norm);
            else scaleObj[norm] = pct;
            cfg.set("/omni/quickHide/scale", scaleObj);
            applyQuickHideState();
        }
        int n = 0;
        if (m_quickHide) {
            if (p.contains("hwnd") && p["hwnd"].is_string() && !p["hwnd"].get<std::string>().empty()) {
                try {
                    HWND hwnd = reinterpret_cast<HWND>(std::stoull(p["hwnd"].get<std::string>()));
                    n = m_quickHide->scaleSingleWindow(hwnd, pct);
                } catch (...) {}
            } else if (!norm.empty()) {
                n = m_quickHide->scaleSingleProcess(norm, pct);
            }
        }
        return json{{"success", true}, {"count", n}};
    });
    bridge.registerHostHandler("omni.quickHide.hideNow", [this](const json&) {
        int n = m_quickHide ? m_quickHide->hideTargets() : 0;
        return json{{"success", true}, {"count", n}, {"hiddenCount", m_quickHide ? m_quickHide->hiddenCount() : 0}};
    });
    bridge.registerHostHandler("omni.quickHide.restoreNow", [this](const json&) {
        int n = m_quickHide ? m_quickHide->restoreAll() : 0;
        return json{{"success", true}, {"count", n}, {"hiddenCount", m_quickHide ? m_quickHide->hiddenCount() : 0}};
    });
    bridge.registerHostHandler("omni.quickHide.scaleNow", [this](const json&) {
        int n = m_quickHide ? m_quickHide->applyScaleToTargets() : 0;
        return json{{"success", true}, {"count", n}};
    });
    bridge.registerHostHandler("omni.quickHide.setSettings", [this](const json& p) {
        auto& cfg = ConfigManager::instance();
        if (p.contains("enabled")) {
            bool en = p["enabled"].get<bool>();
            cfg.set("/plugins/quick_hide/enabled", en);
            cfg.set("/omni/quickHide/enabled", en);
            m_quickHideEnabled.store(en);
        }
        if (p.contains("listMode") && p["listMode"].is_string()) {
            cfg.set("/omni/quickHide/listMode", p["listMode"].get<std::string>() == "window" ? std::string("window") : std::string("process"));
        }
        if (p.contains("showBackgroundProcs")) cfg.set("/omni/quickHide/showBackgroundProcs", p["showBackgroundProcs"].get<bool>());
        if (p.contains("hideTaskbarWhenScaled")) cfg.set("/omni/quickHide/hideTaskbarWhenScaled", p["hideTaskbarWhenScaled"].get<bool>());
        if (p.contains("processes")) cfg.set("/omni/quickHide/processes", p["processes"]);
        if (p.contains("processKeywords")) cfg.set("/omni/quickHide/processKeywords", p["processKeywords"]);
        if (p.contains("processExclusions")) cfg.set("/omni/quickHide/processExclusions", p["processExclusions"]);
        if (p.contains("extraClasses")) cfg.set("/omni/quickHide/extraClasses", p["extraClasses"]);
        if (p.contains("scale")) cfg.set("/omni/quickHide/scale", p["scale"]);
        if (p.contains("hideHotkey")) cfg.set("/omni/quickHide/hideHotkey", p["hideHotkey"].get<std::string>());
        if (p.contains("showHotkey")) cfg.set("/omni/quickHide/showHotkey", p["showHotkey"].get<std::string>());
        if (p.contains("scaleHotkey")) cfg.set("/omni/quickHide/scaleHotkey", p["scaleHotkey"].get<std::string>());
        if (p.contains("muteOnHide")) cfg.set("/omni/quickHide/muteOnHide", p["muteOnHide"].get<bool>());
        if (p.contains("suspendOnHide")) cfg.set("/omni/quickHide/suspendOnHide", p["suspendOnHide"].get<bool>());
        if (p.contains("restoreOnExit")) cfg.set("/omni/quickHide/restoreOnExit", p["restoreOnExit"].get<bool>());
        if (p.contains("watchIntervalMs")) cfg.set("/omni/quickHide/watchIntervalMs", std::clamp(p["watchIntervalMs"].get<int>(), 150, 3000));
        applyQuickHideState();
        return json{{"success", true}};
    });

    // 6. ScreenMagnifier RPC
    bridge.registerHostHandler("omni.magnifier.getState", [this](const json&) {
        auto& cfg = ConfigManager::instance();
        return json{
            {"enabled", m_magnifierEnabled.load()},
            {"zoomFactor", cfg.get<double>("/omni/magnifier/zoomFactor", 2.0)},
            {"lensWidth", cfg.get<int>("/omni/magnifier/lensWidth", 360)},
            {"lensHeight", cfg.get<int>("/omni/magnifier/lensHeight", 240)},
            {"triggerOnMiddleMouse", cfg.get<bool>("/omni/magnifier/triggerOnMiddleMouse", true)}
        };
    });
    bridge.registerHostHandler("omni.magnifier.setSettings", [this](const json& p) {
        auto& cfg = ConfigManager::instance();
        if (p.contains("enabled")) {
            bool en = p["enabled"].get<bool>();
            cfg.set("/plugins/screen_magnifier/enabled", en);
            cfg.set("/omni/magnifier/enabled", en);
            m_magnifierEnabled.store(en);
        }
        if (p.contains("zoomFactor")) cfg.set("/omni/magnifier/zoomFactor", std::clamp(p["zoomFactor"].get<double>(), 1.5, 6.0));
        if (p.contains("lensWidth")) cfg.set("/omni/magnifier/lensWidth", std::clamp(p["lensWidth"].get<int>(), 160, 900));
        if (p.contains("lensHeight")) cfg.set("/omni/magnifier/lensHeight", std::clamp(p["lensHeight"].get<int>(), 120, 600));
        if (p.contains("triggerOnMiddleMouse")) cfg.set("/omni/magnifier/triggerOnMiddleMouse", p["triggerOnMiddleMouse"].get<bool>());
        applyMagnifierState();
        return json{{"success", true}};
    });
}

} // namespace tools3000::omni

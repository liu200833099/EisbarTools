#include "QuickHideEngine.h"

#include <audiopolicy.h>
#include <dwmapi.h>
#include <mmdeviceapi.h>
#include <tlhelp32.h>
#include <wrl/client.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>

#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "ole32.lib")

namespace omnitool::quickhide {

namespace {

using Microsoft::WRL::ComPtr;
using FnNtSuspendProcess = LONG(NTAPI*)(HANDLE);
using FnNtResumeProcess = LONG(NTAPI*)(HANDLE);

std::string toLowerAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

std::string wideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string out(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), len, nullptr, nullptr);
    return out;
}

std::string getWindowClassUtf8(HWND hwnd) {
    wchar_t buf[256] = {};
    int n = GetClassNameW(hwnd, buf, 255);
    return n > 0 ? wideToUtf8(std::wstring(buf, static_cast<size_t>(n))) : std::string();
}

std::string getWindowTitleUtf8(HWND hwnd) {
    wchar_t buf[512] = {};
    int n = GetWindowTextW(hwnd, buf, 511);
    return n > 0 ? wideToUtf8(std::wstring(buf, static_cast<size_t>(n))) : std::string();
}

/// 仅用 PROCESS_QUERY_LIMITED_INFORMATION 获取进程名与完整路径（兼容反作弊受保护进程 & 严守 EDR 红线）
bool queryProcessImageInfo(uint32_t pid, std::string& outFileName, std::string& outFullPath) {
    outFileName.clear();
    outFullPath.clear();
    if (pid == 0) return false;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return false;
    wchar_t buf[MAX_PATH * 2] = {};
    DWORD size = static_cast<DWORD>(std::size(buf));
    bool ok = false;
    if (QueryFullProcessImageNameW(h, 0, buf, &size) && size > 0) {
        std::wstring full(buf, size);
        std::filesystem::path p(full);
        outFullPath = wideToUtf8(full);
        outFileName = wideToUtf8(p.filename().wstring());
        ok = true;
    }
    CloseHandle(h);
    return ok;
}

std::string getProcessNameByPid(uint32_t pid) {
    std::string name, path;
    queryProcessImageInfo(pid, name, path);
    return name;
}

bool isCloakedWindow(HWND hwnd) {
    int cloaked = 0;
    return SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0;
}

bool isShellSystemWindow(const std::string& clsLower) {
    return clsLower == "progman" || clsLower == "workerw" || clsLower == "shell_traywnd" ||
           clsLower == "shell_secondarytraywnd" || clsLower == "windows.ui.core.corewindow";
}

bool isNoiseSystemProc(const std::string& norm) {
    return norm.empty() || norm == "explorer" || norm == "textinputhost" ||
           norm == "applicationframehost" || norm == "shellexperiencehost" ||
           norm == "startmenuexperiencehost" || norm == "searchhost" ||
           norm == "systemsettings" || norm == "lockapp" || norm == "dwm" ||
           norm == "csrss" || norm == "svchost" || norm == "conhost" ||
           norm == "runtimebroker" || norm == "sihost" || norm == "ctfmon";
}

bool isStandardAppWindow(HWND hwnd) {
    if (!IsWindow(hwnd) || !IsWindowVisible(hwnd) || isCloakedWindow(hwnd)) return false;
    if (GetWindow(hwnd, GW_OWNER) != nullptr) return false;
    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if ((ex & WS_EX_TOOLWINDOW) != 0 && (ex & WS_EX_APPWINDOW) == 0) return false;
    RECT rc = {};
    if (!GetWindowRect(hwnd, &rc)) return false;
    if ((rc.right - rc.left) < 40 || (rc.bottom - rc.top) < 30) return false;
    return true;
}

bool rectValid(const RECT& r) {
    return (r.right - r.left) >= 20 && (r.bottom - r.top) >= 20;
}

bool sameSizeApprox(const RECT& a, const RECT& b) {
    int aw = a.right - a.left, ah = a.bottom - a.top;
    int bw = b.right - b.left, bh = b.bottom - b.top;
    if (bw < 20 || bh < 20) return false;
    int tolW = (std::max)(8, bw * 3 / 100);
    int tolH = (std::max)(8, bh * 3 / 100);
    return std::abs(aw - bw) <= tolW && std::abs(ah - bh) <= tolH;
}

struct ComInitGuard {
    bool needUninit = false;
    ComInitGuard() {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        needUninit = SUCCEEDED(hr);
    }
    ~ComInitGuard() {
        if (needUninit) CoUninitialize();
    }
};

} // namespace

std::string QuickHideEngine::normalizeProcName(const std::string& raw) {
    std::string s = toLowerAscii(raw);
    auto isSpace = [](unsigned char c) { return std::isspace(c) != 0; };
    while (!s.empty() && isSpace(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
    while (!s.empty() && isSpace(static_cast<unsigned char>(s.back()))) s.pop_back();
    if (s.size() > 4 && s.substr(s.size() - 4) == ".exe") {
        s.resize(s.size() - 4);
    }
    return s;
}

bool QuickHideEngine::queryProcessStartTicks(uint32_t pid, uint64_t& outTicks) {
    outTicks = 0;
    if (pid == 0) return false;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return false;
    FILETIME createFt = {}, exitFt = {}, kernelFt = {}, userFt = {};
    bool ok = GetProcessTimes(h, &createFt, &exitFt, &kernelFt, &userFt) != FALSE;
    CloseHandle(h);
    if (!ok) return false;
    outTicks = (static_cast<uint64_t>(createFt.dwHighDateTime) << 32) | createFt.dwLowDateTime;
    return true;
}

QuickHideEngine::QuickHideEngine(std::wstring dataDir) : data_dir_(std::move(dataDir)) {
    loadScaleBaseFile();
    loadAndRecoverStateFile();
}

QuickHideEngine::~QuickHideEngine() {
    std::lock_guard<std::mutex> lk(mu_);
    restoreAllScaledTaskbarButtonsUnlocked();
    if (cfg_.restore_on_exit && (!hidden_.empty() || !suspended_pids_.empty())) {
        for (const auto& e : hidden_) {
            if (matchesWindowIdentity(e)) {
                ShowWindowAsync(e.hwnd, SW_SHOW);
            }
        }
        hidden_.clear();
        hidden_hwnds_.clear();
        session_active_ = false;
        unmuteAllUnlocked();
        resumeAllSuspendedUnlocked();
        saveStateFileUnlocked();
    }
}

void QuickHideEngine::updateConfig(const QuickHideConfig& cfg) {
    std::lock_guard<std::mutex> lk(mu_);
    bool taskbarOptTurnedOff = cfg_.hide_taskbar_when_scaled && !cfg.hide_taskbar_when_scaled;
    cfg_ = cfg;
    if (cfg_.list_mode != "window") cfg_.list_mode = "process";
    if (cfg_.suspend_on_hide) cfg_.mute_on_hide = false;
    bool hasDnf = false;
    for (auto& c : cfg_.extra_classes) {
        c = toLowerAscii(c);
        if (c == "dnf_wnd_chat") hasDnf = true;
    }
    if (!hasDnf) cfg_.extra_classes.push_back("dnf_wnd_chat");
    if (taskbarOptTurnedOff) {
        restoreAllScaledTaskbarButtonsUnlocked();
    }
}

QuickHideConfig QuickHideEngine::config() const {
    std::lock_guard<std::mutex> lk(mu_);
    return cfg_;
}

bool QuickHideEngine::isHiddenActive() const {
    std::lock_guard<std::mutex> lk(mu_);
    return session_active_ || !hidden_.empty();
}

size_t QuickHideEngine::hiddenCount() const {
    std::lock_guard<std::mutex> lk(mu_);
    return hidden_.size();
}

bool QuickHideEngine::matchesDefaultExactUnlocked(const std::string& normProc) const {
    if (normProc.empty()) return false;
    for (const auto& p : cfg_.processes) {
        if (normalizeProcName(p) == normProc) return true;
    }
    return false;
}

bool QuickHideEngine::matchesKeywordUnlocked(const std::string& normProc) const {
    if (normProc.empty()) return false;
    for (const auto& kw : cfg_.process_keywords) {
        std::string term = normalizeProcName(kw);
        if (!term.empty() && normProc.find(term) != std::string::npos) return true;
    }
    return false;
}

bool QuickHideEngine::matchesProcessUnlocked(const std::string& normProc) const {
    if (normProc.empty()) return false;
    for (const auto& ex : cfg_.process_exclusions) {
        if (normalizeProcName(ex) == normProc) return false;
    }
    return matchesDefaultExactUnlocked(normProc) || matchesKeywordUnlocked(normProc);
}

bool QuickHideEngine::isWindowCheckedUnlocked(HWND hwnd, const std::string& normProc) const {
    const uintptr_t key = reinterpret_cast<uintptr_t>(hwnd);
    if (window_opted_out_.count(key)) return false;
    if (window_manual_checked_.count(key)) return true;
    return matchesProcessUnlocked(normProc);
}

bool QuickHideEngine::matchesExtraClassUnlocked(const std::string& classLower) const {
    if (classLower.empty()) return false;
    for (const auto& c : cfg_.extra_classes) {
        if (!c.empty() && c == classLower) return true;
    }
    return false;
}

bool QuickHideEngine::matchesWindowIdentity(const HiddenWindowEntry& entry) const {
    if (!entry.hwnd || !IsWindow(entry.hwnd)) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(entry.hwnd, &pid);
    if (pid != entry.pid) return false;
    if (entry.process_start_ticks != 0) {
        uint64_t curTicks = 0;
        if (queryProcessStartTicks(pid, curTicks) && curTicks != entry.process_start_ticks) {
            return false;
        }
    }
    if (!entry.class_name.empty() && toLowerAscii(getWindowClassUtf8(entry.hwnd)) != toLowerAscii(entry.class_name)) {
        return false;
    }
    return true;
}

bool QuickHideEngine::hideOneHwndUnlocked(HWND hwnd, std::unordered_set<uint32_t>& outPids) {
    if (!hwnd || !IsWindow(hwnd) || !IsWindowVisible(hwnd)) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0 || pid == GetCurrentProcessId()) return false;
    if (hidden_hwnds_.count(reinterpret_cast<uintptr_t>(hwnd))) return false;

    std::string cls = getWindowClassUtf8(hwnd);
    if (isShellSystemWindow(toLowerAscii(cls))) return false;

    HiddenWindowEntry e;
    e.hwnd = hwnd;
    e.pid = pid;
    queryProcessStartTicks(pid, e.process_start_ticks);
    e.class_name = cls;
    e.proc_name = normalizeProcName(getProcessNameByPid(pid));
    e.title = getWindowTitleUtf8(hwnd);
    e.placement.length = sizeof(WINDOWPLACEMENT);
    GetWindowPlacement(hwnd, &e.placement);
    GetWindowRect(hwnd, &e.base_rect);

    ShowWindowAsync(hwnd, SW_HIDE);
    hidden_.push_back(std::move(e));
    hidden_hwnds_.insert(reinterpret_cast<uintptr_t>(hwnd));
    outPids.insert(pid);
    return true;
}

int QuickHideEngine::hideTargets() {
    std::lock_guard<std::mutex> lk(mu_);
    DWORD selfPid = GetCurrentProcessId();
    std::unordered_set<uint32_t> targetPids;
    int newlyHidden = 0;
    const bool windowMode = (cfg_.list_mode == "window");

    struct Ctx {
        QuickHideEngine* self;
        DWORD selfPid;
        bool windowMode;
        std::unordered_set<uint32_t>* pids;
        int* count;
    } ctx{this, selfPid, windowMode, &targetPids, &newlyHidden};

    EnumWindows(
        [](HWND hwnd, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<Ctx*>(lp);
            if (!IsWindowVisible(hwnd)) return TRUE;
            DWORD pid = 0;
            GetWindowThreadProcessId(hwnd, &pid);
            if (pid == 0 || pid == c->selfPid) return TRUE;
            if (c->self->hidden_hwnds_.count(reinterpret_cast<uintptr_t>(hwnd))) return TRUE;

            std::string cls = getWindowClassUtf8(hwnd);
            std::string clsLower = toLowerAscii(cls);
            if (isShellSystemWindow(clsLower)) return TRUE;

            std::string proc = normalizeProcName(getProcessNameByPid(pid));
            bool shouldHide = false;
            if (c->windowMode) {
                // 窗口模式：精准只藏勾选中的具体窗口（Chrome/微信多开只藏其一，绝不误伤其他窗口）
                shouldHide = isStandardAppWindow(hwnd) && c->self->isWindowCheckedUnlocked(hwnd, proc);
            } else {
                shouldHide = c->self->matchesProcessUnlocked(proc) || c->self->matchesExtraClassUnlocked(clsLower);
            }
            if (!shouldHide) return TRUE;

            if (c->self->hideOneHwndUnlocked(hwnd, *c->pids)) {
                (*c->count)++;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));

    if (!windowMode) {
        session_active_ = true;
    } else if (newlyHidden > 0) {
        session_active_ = true;
    }
    if (!targetPids.empty()) {
        if (cfg_.suspend_on_hide) {
            suspendProcessesUnlocked(targetPids);
        } else if (cfg_.mute_on_hide) {
            muteProcessesUnlocked(targetPids);
        }
    }
    saveStateFileUnlocked();
    return newlyHidden;
}

int QuickHideEngine::hideSingleWindow(HWND hwnd) {
    std::lock_guard<std::mutex> lk(mu_);
    std::unordered_set<uint32_t> pids;
    if (!hideOneHwndUnlocked(hwnd, pids)) return 0;
    if (!pids.empty()) {
        if (cfg_.suspend_on_hide) suspendProcessesUnlocked(pids);
        else if (cfg_.mute_on_hide) muteProcessesUnlocked(pids);
    }
    saveStateFileUnlocked();
    return 1;
}

int QuickHideEngine::restoreSingleWindow(HWND hwnd) {
    std::lock_guard<std::mutex> lk(mu_);
    uintptr_t key = reinterpret_cast<uintptr_t>(hwnd);
    auto it = std::find_if(hidden_.begin(), hidden_.end(), [&](const auto& e) {
        return reinterpret_cast<uintptr_t>(e.hwnd) == key;
    });
    if (it == hidden_.end()) return 0;
    if (matchesWindowIdentity(*it)) {
        ShowWindowAsync(it->hwnd, it->placement.showCmd == SW_SHOWMAXIMIZED ? SW_SHOWMAXIMIZED : SW_SHOW);
    }
    hidden_.erase(it);
    hidden_hwnds_.erase(key);
    if (hidden_.empty()) {
        session_active_ = false;
        resumeAllSuspendedUnlocked();
        unmuteAllUnlocked();
    }
    saveStateFileUnlocked();
    return 1;
}

int QuickHideEngine::hideSingleProcess(const std::string& normProcRaw) {
    std::lock_guard<std::mutex> lk(mu_);
    std::string target = normalizeProcName(normProcRaw);
    if (target.empty()) return 0;
    DWORD selfPid = GetCurrentProcessId();
    std::unordered_set<uint32_t> pids;
    int count = 0;

    struct Ctx {
        QuickHideEngine* self;
        DWORD selfPid;
        const std::string* target;
        std::unordered_set<uint32_t>* pids;
        int* count;
    } ctx{this, selfPid, &target, &pids, &count};

    EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<Ctx*>(lp);
        if (!IsWindowVisible(hwnd)) return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid == 0 || pid == c->selfPid) return TRUE;
        if (normalizeProcName(getProcessNameByPid(pid)) != *c->target) return TRUE;
        if (c->self->hideOneHwndUnlocked(hwnd, *c->pids)) (*c->count)++;
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));

    if (!pids.empty()) {
        if (cfg_.suspend_on_hide) suspendProcessesUnlocked(pids);
        else if (cfg_.mute_on_hide) muteProcessesUnlocked(pids);
    }
    saveStateFileUnlocked();
    return count;
}

int QuickHideEngine::restoreSingleProcess(const std::string& normProcRaw) {
    std::lock_guard<std::mutex> lk(mu_);
    std::string target = normalizeProcName(normProcRaw);
    if (target.empty()) return 0;
    int count = 0;
    for (auto it = hidden_.begin(); it != hidden_.end();) {
        if (it->proc_name == target) {
            if (matchesWindowIdentity(*it)) {
                ShowWindowAsync(it->hwnd, it->placement.showCmd == SW_SHOWMAXIMIZED ? SW_SHOWMAXIMIZED : SW_SHOW);
                count++;
            }
            hidden_hwnds_.erase(reinterpret_cast<uintptr_t>(it->hwnd));
            it = hidden_.erase(it);
        } else {
            ++it;
        }
    }
    if (hidden_.empty()) {
        session_active_ = false;
        resumeAllSuspendedUnlocked();
        unmuteAllUnlocked();
    }
    saveStateFileUnlocked();
    return count;
}

void QuickHideEngine::setWindowChecked(HWND hwnd, bool checked) {
    std::lock_guard<std::mutex> lk(mu_);
    const uintptr_t key = reinterpret_cast<uintptr_t>(hwnd);
    if (checked) {
        window_opted_out_.erase(key);
        window_manual_checked_.insert(key);
    } else {
        window_manual_checked_.erase(key);
        window_opted_out_.insert(key);
    }
}

void QuickHideEngine::clearWindowSelections() {
    std::lock_guard<std::mutex> lk(mu_);
    window_manual_checked_.clear();
    window_opted_out_.clear();
}

int QuickHideEngine::watchTick() {
    std::lock_guard<std::mutex> lk(mu_);
    if (!session_active_ || cfg_.list_mode == "window") return 0;
    DWORD selfPid = GetCurrentProcessId();
    std::unordered_set<uint32_t> newPids;
    int caught = 0;

    struct Ctx {
        QuickHideEngine* self;
        DWORD selfPid;
        std::unordered_set<uint32_t>* pids;
        int* count;
    } ctx{this, selfPid, &newPids, &caught};

    EnumWindows(
        [](HWND hwnd, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<Ctx*>(lp);
            if (!IsWindowVisible(hwnd)) return TRUE;
            DWORD pid = 0;
            GetWindowThreadProcessId(hwnd, &pid);
            if (pid == 0 || pid == c->selfPid) return TRUE;
            if (c->self->hidden_hwnds_.count(reinterpret_cast<uintptr_t>(hwnd))) return TRUE;

            std::string cls = getWindowClassUtf8(hwnd);
            std::string clsLower = toLowerAscii(cls);
            if (isShellSystemWindow(clsLower)) return TRUE;
            std::string proc = normalizeProcName(getProcessNameByPid(pid));
            if (!c->self->matchesProcessUnlocked(proc) && !c->self->matchesExtraClassUnlocked(clsLower)) return TRUE;

            if (c->self->hideOneHwndUnlocked(hwnd, *c->pids)) {
                (*c->count)++;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));

    if (!newPids.empty()) {
        if (cfg_.suspend_on_hide) suspendProcessesUnlocked(newPids);
        else if (cfg_.mute_on_hide) muteProcessesUnlocked(newPids);
        saveStateFileUnlocked();
    }
    return caught;
}

int QuickHideEngine::restoreAll() {
    std::lock_guard<std::mutex> lk(mu_);
    session_active_ = false;
    resumeAllSuspendedUnlocked();
    unmuteAllUnlocked();
    restoreAllScaledTaskbarButtonsUnlocked();

    int restored = 0;
    for (const auto& e : hidden_) {
        if (!matchesWindowIdentity(e)) continue;
        if (e.placement.showCmd == SW_SHOWMAXIMIZED) {
            ShowWindowAsync(e.hwnd, SW_SHOWMAXIMIZED);
        } else {
            ShowWindowAsync(e.hwnd, SW_SHOW);
        }
        restored++;
    }
    hidden_.clear();
    hidden_hwnds_.clear();
    saveStateFileUnlocked();
    return restored;
}

RECT QuickHideEngine::resolveBaseRectUnlocked(const std::string& key, const RECT& current) {
    if (!rectValid(current)) return current;
    auto it = scale_targets_.find(key);
    if (it == scale_targets_.end()) return current;
    const auto& st = it->second;
    if (st.has_applied && rectValid(st.applied_rect) && sameSizeApprox(current, st.applied_rect)) {
        int w = st.base_rect.right - st.base_rect.left;
        int h = st.base_rect.bottom - st.base_rect.top;
        return RECT{current.left, current.top, current.left + w, current.top + h};
    }
    return current;
}

void QuickHideEngine::rememberBaseAndAppliedUnlocked(const std::string& key, const RECT& base, const RECT& applied) {
    ScaleTargetState& st = scale_targets_[key];
    st.base_rect = base;
    st.applied_rect = applied;
    st.has_applied = true;
}

void QuickHideEngine::applyTaskbarHiddenForScaledUnlocked(HWND hwnd, bool hideFromTaskbar) {
    if (!hwnd || !IsWindow(hwnd)) return;
    uintptr_t key = reinterpret_cast<uintptr_t>(hwnd);
    if (hideFromTaskbar) {
        if (!scaled_taskbar_orig_exstyle_.count(key)) {
            LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
            scaled_taskbar_orig_exstyle_[key] = ex;
            LONG_PTR next = (ex | WS_EX_TOOLWINDOW) & ~WS_EX_APPWINDOW;
            if (next != ex) {
                ShowWindow(hwnd, SW_HIDE);
                SetWindowLongPtrW(hwnd, GWL_EXSTYLE, next);
                ShowWindow(hwnd, SW_SHOWNOACTIVATE);
            }
        }
    } else {
        auto it = scaled_taskbar_orig_exstyle_.find(key);
        if (it != scaled_taskbar_orig_exstyle_.end()) {
            ShowWindow(hwnd, SW_HIDE);
            SetWindowLongPtrW(hwnd, GWL_EXSTYLE, it->second);
            ShowWindow(hwnd, SW_SHOWNOACTIVATE);
            scaled_taskbar_orig_exstyle_.erase(it);
        }
    }
}

void QuickHideEngine::restoreAllScaledTaskbarButtonsUnlocked() {
    for (const auto& [k, origEx] : scaled_taskbar_orig_exstyle_) {
        HWND hwnd = reinterpret_cast<HWND>(k);
        if (IsWindow(hwnd)) {
            bool vis = IsWindowVisible(hwnd) != FALSE;
            if (vis) ShowWindow(hwnd, SW_HIDE);
            SetWindowLongPtrW(hwnd, GWL_EXSTYLE, origEx);
            if (vis) ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        }
    }
    scaled_taskbar_orig_exstyle_.clear();
}

bool QuickHideEngine::scaleOneHwndUnlocked(HWND hwnd, const std::string& proc, int pct) {
    if (!hwnd || !IsWindow(hwnd) || !IsWindowVisible(hwnd) || IsIconic(hwnd) || isCloakedWindow(hwnd)) return false;
    pct = std::clamp(pct, 25, 100);
    std::string cls = getWindowClassUtf8(hwnd);
    std::string key = proc + "|" + cls;
    RECT cur = {};
    if (!GetWindowRect(hwnd, &cur) || !rectValid(cur)) return false;

    if (IsZoomed(hwnd) && pct < 100) {
        ShowWindow(hwnd, SW_RESTORE);
        GetWindowRect(hwnd, &cur);
    }

    RECT base = resolveBaseRectUnlocked(key, cur);
    int bw = base.right - base.left;
    int bh = base.bottom - base.top;
    int nw = (std::max)(160, static_cast<int>(std::lround(bw * (pct / 100.0))));
    int nh = (std::max)(120, static_cast<int>(std::lround(bh * (pct / 100.0))));

    int nx = base.left;
    int ny = base.top;
    if (pct < 100) {
        HMONITOR hm = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi = {};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(hm, &mi)) {
            nx = mi.rcWork.right - nw - 12;
            ny = mi.rcWork.bottom - nh - 12;
        }
    }
    SetWindowPos(hwnd, nullptr, nx, ny, nw, nh, SWP_NOZORDER | SWP_NOACTIVATE);
    RECT applied = {};
    if (GetWindowRect(hwnd, &applied)) {
        rememberBaseAndAppliedUnlocked(key, base, applied);
    }
    applyTaskbarHiddenForScaledUnlocked(hwnd, cfg_.hide_taskbar_when_scaled && pct < 100);
    return true;
}

int QuickHideEngine::scaleSingleWindow(HWND hwnd, int pct) {
    std::lock_guard<std::mutex> lk(mu_);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    std::string proc = normalizeProcName(getProcessNameByPid(pid));
    if (!scaleOneHwndUnlocked(hwnd, proc, pct)) return 0;
    saveScaleBaseFileUnlocked();
    return 1;
}

int QuickHideEngine::scaleSingleProcess(const std::string& normProcRaw, int pct) {
    std::lock_guard<std::mutex> lk(mu_);
    std::string target = normalizeProcName(normProcRaw);
    if (target.empty()) return 0;
    DWORD selfPid = GetCurrentProcessId();
    int count = 0;

    struct Ctx {
        QuickHideEngine* self;
        DWORD selfPid;
        const std::string* target;
        int pct;
        int* count;
    } ctx{this, selfPid, &target, pct, &count};

    EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<Ctx*>(lp);
        if (!IsWindowVisible(hwnd) || IsIconic(hwnd) || isCloakedWindow(hwnd)) return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid == 0 || pid == c->selfPid) return TRUE;
        if (normalizeProcName(getProcessNameByPid(pid)) != *c->target) return TRUE;
        if (c->self->scaleOneHwndUnlocked(hwnd, *c->target, c->pct)) (*c->count)++;
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));

    if (count > 0) saveScaleBaseFileUnlocked();
    return count;
}

int QuickHideEngine::applyScaleToTargets() {
    std::lock_guard<std::mutex> lk(mu_);
    DWORD selfPid = GetCurrentProcessId();
    int scaledCount = 0;
    const bool windowMode = (cfg_.list_mode == "window");

    struct Ctx {
        QuickHideEngine* self;
        DWORD selfPid;
        bool windowMode;
        int* count;
    } ctx{this, selfPid, windowMode, &scaledCount};

    EnumWindows(
        [](HWND hwnd, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<Ctx*>(lp);
            if (!IsWindowVisible(hwnd) || IsIconic(hwnd) || isCloakedWindow(hwnd)) return TRUE;
            DWORD pid = 0;
            GetWindowThreadProcessId(hwnd, &pid);
            if (pid == 0 || pid == c->selfPid) return TRUE;
            std::string proc = normalizeProcName(getProcessNameByPid(pid));
            bool match = c->windowMode
                ? (isStandardAppWindow(hwnd) && c->self->isWindowCheckedUnlocked(hwnd, proc))
                : c->self->matchesProcessUnlocked(proc);
            if (!match) return TRUE;

            int pct = 100;
            auto it = c->self->cfg_.scale_percent.find(proc);
            if (it != c->self->cfg_.scale_percent.end()) pct = std::clamp(it->second, 25, 100);
            if (c->self->scaleOneHwndUnlocked(hwnd, proc, pct)) {
                (*c->count)++;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));

    if (scaledCount > 0) saveScaleBaseFileUnlocked();
    return scaledCount;
}

std::vector<RunningProcessItem> QuickHideEngine::listRunningProcesses() const {
    std::lock_guard<std::mutex> lk(mu_);
    DWORD selfPid = GetCurrentProcessId();
    std::unordered_map<std::string, RunningProcessItem> map;

    // 1. 先纳入已隐藏的窗口（保障隐藏后列表中仍可见并标记 hidden=true，可右键单还原）
    for (const auto& e : hidden_) {
        if (e.proc_name.empty()) continue;
        auto& item = map[e.proc_name];
        if (item.norm_name.empty()) {
            std::string fn, fp;
            queryProcessImageInfo(e.pid, fn, fp);
            item.norm_name = e.proc_name;
            item.display_name = fn.empty() ? e.proc_name : fn;
            item.exe_path = fp;
            item.window_title = e.title;
            item.is_default = matchesDefaultExactUnlocked(e.proc_name);
            item.matched_by_keyword = matchesKeywordUnlocked(e.proc_name);
            item.checked = matchesProcessUnlocked(e.proc_name);
            auto sit = cfg_.scale_percent.find(e.proc_name);
            item.scale_percent = (sit != cfg_.scale_percent.end()) ? sit->second : 100;
        }
        item.hidden = true;
        item.window_count++;
    }

    // 2. 枚举当前可见顶层窗口
    struct Ctx {
        const QuickHideEngine* self;
        DWORD selfPid;
        std::unordered_map<std::string, RunningProcessItem>* map;
    } ctx{this, selfPid, &map};

    EnumWindows(
        [](HWND hwnd, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<Ctx*>(lp);
            if (!isStandardAppWindow(hwnd)) return TRUE;
            DWORD pid = 0;
            GetWindowThreadProcessId(hwnd, &pid);
            if (pid == 0 || pid == c->selfPid) return TRUE;
            std::string rawName, fullPath;
            queryProcessImageInfo(pid, rawName, fullPath);
            std::string norm = normalizeProcName(rawName);
            if (isNoiseSystemProc(norm)) return TRUE;

            std::string title = getWindowTitleUtf8(hwnd);
            auto& item = (*c->map)[norm];
            if (item.norm_name.empty()) {
                item.norm_name = norm;
                item.display_name = rawName;
                item.exe_path = fullPath;
                item.window_title = title;
                item.is_default = c->self->matchesDefaultExactUnlocked(norm);
                item.matched_by_keyword = c->self->matchesKeywordUnlocked(norm);
                item.checked = c->self->matchesProcessUnlocked(norm);
                auto sit = c->self->cfg_.scale_percent.find(norm);
                item.scale_percent = (sit != c->self->cfg_.scale_percent.end()) ? sit->second : 100;
            } else if (item.window_title.empty() && !title.empty()) {
                item.window_title = title;
            }
            item.window_count++;
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));

    // 3. 若开启“显示后台/托盘进程”，补充 Toolhelp32 快照中用户态进程
    if (cfg_.show_background_procs) {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap != INVALID_HANDLE_VALUE) {
            PROCESSENTRY32W pe = {};
            pe.dwSize = sizeof(pe);
            if (Process32FirstW(snap, &pe)) {
                do {
                    if (pe.th32ProcessID == 0 || pe.th32ProcessID == selfPid) continue;
                    std::string fn = wideToUtf8(pe.szExeFile);
                    std::string norm = normalizeProcName(fn);
                    if (isNoiseSystemProc(norm) || map.count(norm)) continue;
                    std::string qFn, qPath;
                    if (!queryProcessImageInfo(pe.th32ProcessID, qFn, qPath) || qPath.empty()) continue;
                    auto& item = map[norm];
                    item.norm_name = norm;
                    item.display_name = qFn.empty() ? fn : qFn;
                    item.exe_path = qPath;
                    item.is_default = matchesDefaultExactUnlocked(norm);
                    item.matched_by_keyword = matchesKeywordUnlocked(norm);
                    item.checked = matchesProcessUnlocked(norm);
                    auto sit = cfg_.scale_percent.find(norm);
                    item.scale_percent = (sit != cfg_.scale_percent.end()) ? sit->second : 100;
                } while (Process32NextW(snap, &pe));
            }
            CloseHandle(snap);
        }
    }

    std::vector<RunningProcessItem> out;
    out.reserve(map.size());
    for (auto& kv : map) out.push_back(std::move(kv.second));
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) {
        if (a.checked != b.checked) return a.checked > b.checked;
        if ((a.window_count > 0) != (b.window_count > 0)) return a.window_count > b.window_count;
        return a.norm_name < b.norm_name;
    });
    return out;
}

std::vector<RunningWindowItem> QuickHideEngine::listRunningWindows() const {
    std::lock_guard<std::mutex> lk(mu_);
    DWORD selfPid = GetCurrentProcessId();
    std::vector<RunningWindowItem> out;
    std::unordered_set<uintptr_t> seen;

    // 1. 已隐藏窗口优先展示（标记 hidden=true）
    for (const auto& e : hidden_) {
        if (!matchesWindowIdentity(e)) continue;
        uintptr_t hKey = reinterpret_cast<uintptr_t>(e.hwnd);
        if (!seen.insert(hKey).second) continue;
        std::string fn, fp;
        queryProcessImageInfo(e.pid, fn, fp);
        RunningWindowItem item;
        item.hwnd = hKey;
        item.pid = e.pid;
        item.norm_name = e.proc_name;
        item.display_name = fn.empty() ? e.proc_name : fn;
        item.window_title = e.title.empty() ? getWindowTitleUtf8(e.hwnd) : e.title;
        item.exe_path = fp;
        item.is_default_process = matchesDefaultExactUnlocked(e.proc_name);
        auto sit = cfg_.scale_percent.find(e.proc_name);
        item.scale_percent = (sit != cfg_.scale_percent.end()) ? sit->second : 100;
        item.hidden = true;
        item.checked = isWindowCheckedUnlocked(e.hwnd, e.proc_name);
        out.push_back(std::move(item));
    }

    // 2. 当前可见独立窗口
    struct Ctx {
        const QuickHideEngine* self;
        DWORD selfPid;
        std::unordered_set<uintptr_t>* seen;
        std::vector<RunningWindowItem>* out;
    } ctx{this, selfPid, &seen, &out};

    EnumWindows(
        [](HWND hwnd, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<Ctx*>(lp);
            if (!isStandardAppWindow(hwnd)) return TRUE;
            uintptr_t hKey = reinterpret_cast<uintptr_t>(hwnd);
            if (c->seen->count(hKey)) return TRUE;
            DWORD pid = 0;
            GetWindowThreadProcessId(hwnd, &pid);
            if (pid == 0 || pid == c->selfPid) return TRUE;
            std::string rawName, fullPath;
            queryProcessImageInfo(pid, rawName, fullPath);
            std::string norm = normalizeProcName(rawName);
            if (isNoiseSystemProc(norm)) return TRUE;

            RunningWindowItem item;
            item.hwnd = hKey;
            item.pid = pid;
            item.norm_name = norm;
            item.display_name = rawName;
            item.window_title = getWindowTitleUtf8(hwnd);
            item.exe_path = fullPath;
            item.is_default_process = c->self->matchesDefaultExactUnlocked(norm);
            auto sit = c->self->cfg_.scale_percent.find(norm);
            item.scale_percent = (sit != c->self->cfg_.scale_percent.end()) ? sit->second : 100;
            item.hidden = false;
            item.checked = c->self->isWindowCheckedUnlocked(hwnd, norm);
            c->seen->insert(hKey);
            c->out->push_back(std::move(item));
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));

    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) {
        if (a.hidden != b.hidden) return a.hidden > b.hidden;
        if (a.checked != b.checked) return a.checked > b.checked;
        if (a.norm_name != b.norm_name) return a.norm_name < b.norm_name;
        return a.window_title < b.window_title;
    });
    return out;
}

void QuickHideEngine::muteProcessesUnlocked(const std::unordered_set<uint32_t>& pids) {
    ComInitGuard com;
    ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator)))) return;

    ComPtr<IMMDeviceCollection> devices;
    if (FAILED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &devices))) return;

    UINT devCount = 0;
    devices->GetCount(&devCount);
    for (UINT d = 0; d < devCount; ++d) {
        ComPtr<IMMDevice> dev;
        if (FAILED(devices->Item(d, &dev))) continue;
        ComPtr<IAudioSessionManager2> mgr;
        if (FAILED(dev->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(mgr.GetAddressOf())))) continue;
        ComPtr<IAudioSessionEnumerator> sessions;
        if (FAILED(mgr->GetSessionEnumerator(&sessions))) continue;
        int count = 0;
        sessions->GetCount(&count);
        for (int i = 0; i < count; ++i) {
            ComPtr<IAudioSessionControl> ctrl;
            if (FAILED(sessions->GetSession(i, &ctrl))) continue;
            ComPtr<IAudioSessionControl2> ctrl2;
            if (FAILED(ctrl.As(&ctrl2))) continue;
            DWORD spid = 0;
            if (FAILED(ctrl2->GetProcessId(&spid)) || !pids.count(spid)) continue;

            LPWSTR instId = nullptr;
            if (FAILED(ctrl2->GetSessionInstanceIdentifier(&instId)) || !instId) continue;
            std::wstring key(instId);
            CoTaskMemFree(instId);

            ComPtr<ISimpleAudioVolume> vol;
            if (SUCCEEDED(ctrl.As(&vol))) {
                BOOL wasMuted = FALSE;
                if (SUCCEEDED(vol->GetMute(&wasMuted))) {
                    if (!saved_mute_states_.count(key)) {
                        saved_mute_states_[key] = (wasMuted != FALSE);
                    }
                    vol->SetMute(TRUE, nullptr);
                }
            }
        }
    }
}

void QuickHideEngine::unmuteAllUnlocked() {
    if (saved_mute_states_.empty()) return;
    ComInitGuard com;
    ComPtr<IMMDeviceEnumerator> enumerator;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator)))) {
        ComPtr<IMMDeviceCollection> devices;
        if (SUCCEEDED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &devices))) {
            UINT devCount = 0;
            devices->GetCount(&devCount);
            for (UINT d = 0; d < devCount; ++d) {
                ComPtr<IMMDevice> dev;
                if (FAILED(devices->Item(d, &dev))) continue;
                ComPtr<IAudioSessionManager2> mgr;
                if (FAILED(dev->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(mgr.GetAddressOf())))) continue;
                ComPtr<IAudioSessionEnumerator> sessions;
                if (FAILED(mgr->GetSessionEnumerator(&sessions))) continue;
                int count = 0;
                sessions->GetCount(&count);
                for (int i = 0; i < count; ++i) {
                    ComPtr<IAudioSessionControl> ctrl;
                    if (FAILED(sessions->GetSession(i, &ctrl))) continue;
                    ComPtr<IAudioSessionControl2> ctrl2;
                    if (FAILED(ctrl.As(&ctrl2))) continue;
                    LPWSTR instId = nullptr;
                    if (FAILED(ctrl2->GetSessionInstanceIdentifier(&instId)) || !instId) continue;
                    std::wstring key(instId);
                    CoTaskMemFree(instId);
                    auto it = saved_mute_states_.find(key);
                    if (it != saved_mute_states_.end()) {
                        ComPtr<ISimpleAudioVolume> vol;
                        if (SUCCEEDED(ctrl.As(&vol))) {
                            vol->SetMute(it->second ? TRUE : FALSE, nullptr);
                        }
                    }
                }
            }
        }
    }
    saved_mute_states_.clear();
}

void QuickHideEngine::suspendProcessesUnlocked(const std::unordered_set<uint32_t>& pids) {
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!ntdll) return;
    auto fn = reinterpret_cast<FnNtSuspendProcess>(GetProcAddress(ntdll, "NtSuspendProcess"));
    if (!fn) return;
    for (uint32_t pid : pids) {
        uint64_t ticks = 0;
        if (!queryProcessStartTicks(pid, ticks)) continue;
        bool already = std::any_of(suspended_pids_.begin(), suspended_pids_.end(),
                                   [&](const auto& p) { return p.first == pid && p.second == ticks; });
        if (already) continue;
        HANDLE h = OpenProcess(PROCESS_SUSPEND_RESUME | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (h) {
            if (fn(h) >= 0) suspended_pids_.emplace_back(pid, ticks);
            CloseHandle(h);
        }
    }
}

void QuickHideEngine::resumeAllSuspendedUnlocked() {
    if (suspended_pids_.empty()) return;
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    auto fn = ntdll ? reinterpret_cast<FnNtResumeProcess>(GetProcAddress(ntdll, "NtResumeProcess")) : nullptr;
    if (fn) {
        for (const auto& [pid, ticks] : suspended_pids_) {
            uint64_t curTicks = 0;
            if (!queryProcessStartTicks(pid, curTicks) || curTicks != ticks) continue;
            HANDLE h = OpenProcess(PROCESS_SUSPEND_RESUME | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
            if (h) {
                fn(h);
                CloseHandle(h);
            }
        }
    }
    suspended_pids_.clear();
}

void QuickHideEngine::saveStateFileUnlocked() {
    try {
        std::filesystem::create_directories(data_dir_);
        auto path = std::filesystem::path(data_dir_) / L"quickhide_state.txt";
        std::ofstream f(path, std::ios::trunc);
        for (const auto& e : hidden_) {
            f << reinterpret_cast<uintptr_t>(e.hwnd) << "|" << e.pid << "|" << e.process_start_ticks
              << "|" << e.class_name << "|" << e.placement.showCmd << "\n";
        }
    } catch (...) {}
}

void QuickHideEngine::loadAndRecoverStateFile() {
    try {
        auto path = std::filesystem::path(data_dir_) / L"quickhide_state.txt";
        if (!std::filesystem::exists(path)) return;
        std::ifstream f(path);
        std::string line;
        while (std::getline(f, line)) {
            if (line.empty()) continue;
            std::stringstream ss(line);
            std::string sHwnd, sPid, sTicks, sCls, sCmd;
            if (!std::getline(ss, sHwnd, '|') || !std::getline(ss, sPid, '|') ||
                !std::getline(ss, sTicks, '|') || !std::getline(ss, sCls, '|')) continue;
            std::getline(ss, sCmd);
            HiddenWindowEntry e;
            e.hwnd = reinterpret_cast<HWND>(std::stoull(sHwnd));
            e.pid = static_cast<uint32_t>(std::stoul(sPid));
            e.process_start_ticks = std::stoull(sTicks);
            e.class_name = sCls;
            if (matchesWindowIdentity(e)) {
                ShowWindowAsync(e.hwnd, SW_SHOW);
            }
        }
        std::error_code ec;
        std::filesystem::remove(path, ec);
    } catch (...) {}
}

void QuickHideEngine::saveScaleBaseFileUnlocked() {
    try {
        std::filesystem::create_directories(data_dir_);
        auto path = std::filesystem::path(data_dir_) / L"quickhide_scale_base.txt";
        std::ofstream f(path, std::ios::trunc);
        for (const auto& [k, st] : scale_targets_) {
            if (!rectValid(st.base_rect)) continue;
            f << k << "@" << st.base_rect.left << "," << st.base_rect.top << ","
              << st.base_rect.right << "," << st.base_rect.bottom;
            if (st.has_applied && rectValid(st.applied_rect)) {
                f << "@" << st.applied_rect.left << "," << st.applied_rect.top << ","
                  << st.applied_rect.right << "," << st.applied_rect.bottom;
            }
            f << "\n";
        }
    } catch (...) {}
}

void QuickHideEngine::loadScaleBaseFile() {
    try {
        auto path = std::filesystem::path(data_dir_) / L"quickhide_scale_base.txt";
        if (!std::filesystem::exists(path)) return;
        auto parseRect = [](const std::string& s, RECT& r) {
            int l = 0, t = 0, rt = 0, b = 0;
            char c1, c2, c3;
            std::istringstream iss(s);
            if (!(iss >> l >> c1 >> t >> c2 >> rt >> c3 >> b)) return false;
            r = RECT{l, t, rt, b};
            return rectValid(r);
        };
        std::ifstream f(path);
        std::string line;
        while (std::getline(f, line)) {
            if (line.empty() || line[0] == '#') continue;
            auto p1 = line.find('@');
            if (p1 == std::string::npos) continue;
            std::string key = line.substr(0, p1);
            std::string rest = line.substr(p1 + 1);
            auto p2 = rest.find('@');
            ScaleTargetState st;
            if (!parseRect(p2 == std::string::npos ? rest : rest.substr(0, p2), st.base_rect)) continue;
            if (p2 != std::string::npos && parseRect(rest.substr(p2 + 1), st.applied_rect)) {
                st.has_applied = true;
            }
            scale_targets_[key] = st;
        }
    } catch (...) {}
}

} // namespace omnitool::quickhide

#include "MultiSlotTray.h"

#include <objidl.h>
#include <gdiplus.h>
#include <shellapi.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <sstream>

#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "gdiplus.lib")

namespace omnitool::tray {

namespace {

struct GdiplusGuard {
    ULONG_PTR token = 0;
    GdiplusGuard() {
        Gdiplus::GdiplusStartupInput input;
        Gdiplus::GdiplusStartup(&token, &input, nullptr);
    }
    ~GdiplusGuard() {
        if (token) Gdiplus::GdiplusShutdown(token);
    }
};

void ensureGdiplusStarted() {
    static GdiplusGuard guard;
    (void)guard;
}

std::wstring capacityLabel(int capacity, bool estimated) {
    return capacity < 0 ? L"未上报" : (estimated ? L"≈" : L"") + std::to_wstring(capacity) + L"%";
}

std::string batteryIconKey(const TrayBatteryBadge& badge) {
    if (badge.capacity < 0) return "unknown";
    if (badge.charging) return "chg";
    return std::to_string(std::clamp(((badge.capacity + 2) / 5) * 5, 0, 100));
}

std::wstring buildTrayPngFilename(int capacity, bool charging, bool offline, const std::string& deviceType) {
    // 精确对应 BatteryHub tray.js 的文件命名规范：tray[-kind]-<bucket|charging|offline>.png
    std::wstring prefix = L"tray-";
    if (deviceType == "mouse" || deviceType == "keyboard" || deviceType == "headset" ||
        deviceType == "controller" || deviceType == "camera") {
        prefix += std::wstring(deviceType.begin(), deviceType.end()) + L"-";
    }
    if (offline) return prefix + L"offline.png";
    if (charging) return prefix + L"charging.png";
    int bucket = std::clamp(((capacity + 2) / 5) * 5, 0, 100);
    return prefix + std::to_wstring(bucket) + L".png";
}

HICON loadPngAsIcon(const std::filesystem::path& filePath) {
    if (!std::filesystem::exists(filePath)) return nullptr;
    ensureGdiplusStarted();
    Gdiplus::Bitmap bmp(filePath.c_str());
    if (bmp.GetLastStatus() != Gdiplus::Ok) return nullptr;
    HICON icon = nullptr;
    if (bmp.GetHICON(&icon) != Gdiplus::Ok) return nullptr;
    return icon;
}

std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0) return {};
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), len);
    return out;
}

} // namespace

MultiSlotTrayManager::MultiSlotTrayManager() = default;

MultiSlotTrayManager::~MultiSlotTrayManager() {
    shutdown();
}

GUID MultiSlotTrayManager::slotGuid(size_t slotIndex) {
    // 固定确定性 GUID（每个槽位永久不变，保障 Win11 固定到任务栏后断线重连仍留在原位）
    GUID g = {0x9D4E7A20u + static_cast<unsigned long>(slotIndex), 0xB831, 0x4F2A, {0xA1, 0x6C, 0x3E, 0x77, 0x42, 0x90, 0x55, static_cast<unsigned char>(0x10 + slotIndex)}};
    return g;
}

bool MultiSlotTrayManager::queryIsLightTaskbar() {
    DWORD val = 0;
    DWORD sz = sizeof(val);
    LONG rc = RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"SystemUsesLightTheme",
        RRF_RT_REG_DWORD,
        nullptr,
        &val,
        &sz);
    return (rc == ERROR_SUCCESS) && (val == 1);
}

bool MultiSlotTrayManager::initialize(
    HWND messageHwnd,
    UINT callbackMsg,
    std::wstring assetsRootDir,
    std::function<void(int, const RECT&)> onLeftClick,
    std::function<void(int, POINT)> onRightClick) {
    msg_hwnd_ = messageHwnd;
    callback_msg_ = callbackMsg;
    assets_root_ = std::move(assetsRootDir);
    on_left_click_ = std::move(onLeftClick);
    on_right_click_ = std::move(onRightClick);
    light_taskbar_ = queryIsLightTaskbar();
    return msg_hwnd_ != nullptr;
}

void MultiSlotTrayManager::shutdown() {
    for (size_t i = 0; i < kMaxDeviceSlots; ++i) {
        hideSlot(i);
    }
    for (auto& kv : icon_cache_) {
        if (kv.second) DestroyIcon(kv.second);
    }
    icon_cache_.clear();
}

void MultiSlotTrayManager::setMode(BatteryTrayMode mode) {
    if (mode_ == mode) return;
    mode_ = mode;
    rerenderAll();
}

void MultiSlotTrayManager::setEnabled(bool enabled) {
    if (enabled_ == enabled) return;
    enabled_ = enabled;
    rerenderAll();
}

void MultiSlotTrayManager::setShowDeviceType(bool showType) {
    if (show_type_ == showType) return;
    show_type_ = showType;
    rerenderAll();
}

void MultiSlotTrayManager::updateDevices(const std::vector<TrayBatteryBadge>& devices) {
    devices_ = devices;
    rerenderAll();
}

void MultiSlotTrayManager::handleSettingChange() {
    bool isLight = queryIsLightTaskbar();
    if (isLight != light_taskbar_) {
        light_taskbar_ = isLight;
        rerenderAll();
    }
}

void MultiSlotTrayManager::handleTaskbarCreated() {
    for (auto& s : slots_) {
        s.visible = false;
        s.last_render_key.clear();
    }
    rerenderAll();
}

bool MultiSlotTrayManager::handleTrayCallback(WPARAM wp, LPARAM lp) {
    UINT evt = LOWORD(lp);
    // NOTIFYICON_VERSION_4 packs the slot ID into lParam, older shells use wParam.
    const UINT id = HIWORD(lp) ? HIWORD(lp) : static_cast<UINT>(wp);
    int slotIdx = static_cast<int>(id) - 1000;
    if (slotIdx < 0 || slotIdx >= static_cast<int>(kMaxDeviceSlots)) return false;

    if (evt == WM_LBUTTONUP || evt == NIN_SELECT || evt == NIN_KEYSELECT) {
        NOTIFYICONIDENTIFIER nii = {};
        nii.cbSize = sizeof(nii);
        nii.hWnd = msg_hwnd_;
        nii.guidItem = slotGuid(static_cast<size_t>(slotIdx));
        RECT rc = {};
        if (FAILED(Shell_NotifyIconGetRect(&nii, &rc))) {
            POINT pt = {};
            GetCursorPos(&pt);
            rc = {pt.x - 12, pt.y - 12, pt.x + 12, pt.y + 12};
        }
        if (on_left_click_) on_left_click_(slotIdx, rc);
        return true;
    }
    if (evt == WM_RBUTTONUP || evt == WM_CONTEXTMENU) {
        POINT pt = {};
        GetCursorPos(&pt);
        if (on_right_click_) on_right_click_(slotIdx, pt);
        return true;
    }
    return false;
}

void MultiSlotTrayManager::hideSlot(size_t index) {
    if (index >= kMaxDeviceSlots || !slots_[index].visible || !msg_hwnd_) return;
    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = msg_hwnd_;
    nid.uFlags = NIF_GUID;
    nid.guidItem = slotGuid(index);
    Shell_NotifyIconW(NIM_DELETE, &nid);
    slots_[index].visible = false;
    slots_[index].last_render_key.clear();
    slots_[index].last_tooltip.clear();
}

void MultiSlotTrayManager::rerenderAll() {
    if (!msg_hwnd_) return;
    if (!enabled_) {
        for (size_t i = 0; i < kMaxDeviceSlots; ++i) hideSlot(i);
        return;
    }

    // 沿用扫描结果的顺序，已上报电量的设备优先占用有限的托盘槽位。
    std::vector<TrayBatteryBadge> active;
    for (const auto& d : devices_) {
        if (!d.offline) active.push_back(d);
    }

    if (mode_ == BatteryTrayMode::List) {
        for (size_t i = 1; i < kMaxDeviceSlots; ++i) hideSlot(i);
        if (active.empty()) {
            hideSlot(0);
            return;
        }
        // 汇总模式：槽位 0 显示最紧迫（最低电量）图标，Tooltip 列出全部在线设备
        const auto& urgent = active.front();
        std::wstringstream tip;
        for (size_t i = 0; i < active.size(); ++i) {
            if (i > 0) tip << L"\n";
            tip << utf8ToWide(active[i].name) << L": "
                << capacityLabel(active[i].capacity, active[i].estimated);
            if (active[i].charging) tip << L" ⚡";
        }
        std::string key = std::string(light_taskbar_ ? "L:" : "D:") + "list:" + batteryIconKey(urgent);
        showOrUpdateSlot(0, key, tip.str(), urgent.capacity, urgent.charging, false, "");
        return;
    }

    // PerDevice 模式：每个在线设备独占一个固定 GUID 槽位
    size_t count = (std::min)(active.size(), kMaxDeviceSlots);
    for (size_t i = 0; i < count; ++i) {
        const auto& d = active[i];
        std::string typeTag = show_type_ ? d.device_type : "";
        std::string key = std::string(light_taskbar_ ? "L:" : "D:") + typeTag + ":" + batteryIconKey(d);
        std::wstring tip = utf8ToWide(d.name) + L" · " + capacityLabel(d.capacity, d.estimated) +
                           (d.charging ? L" (充电中)" : L"");
        showOrUpdateSlot(i, key, tip, d.capacity, d.charging, false, typeTag);
    }
    for (size_t i = count; i < kMaxDeviceSlots; ++i) {
        hideSlot(i);
    }
}

void MultiSlotTrayManager::showOrUpdateSlot(
    size_t index,
    const std::string& renderKey,
    const std::wstring& tooltip,
    int capacity,
    bool charging,
    bool offline,
    const std::string& deviceType) {
    auto& st = slots_[index];
    if (st.visible && st.last_render_key == renderKey && st.last_tooltip == tooltip) {
        return; // 无变化不重绘，零闪烁
    }
    HICON icon = acquireIcon(renderKey, capacity, charging, offline, deviceType);
    if (!icon) return;

    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = msg_hwnd_;
    nid.uID = static_cast<UINT>(1000 + index);
    nid.uFlags = NIF_GUID | NIF_ICON | NIF_TIP | NIF_MESSAGE | NIF_SHOWTIP;
    nid.guidItem = slotGuid(index);
    nid.uCallbackMessage = callback_msg_;
    nid.hIcon = icon;
    wcsncpy_s(nid.szTip, tooltip.c_str(), _TRUNCATE);

    BOOL ok = Shell_NotifyIconW(st.visible ? NIM_MODIFY : NIM_ADD, &nid);
    if (!ok && st.visible) {
        ok = Shell_NotifyIconW(NIM_ADD, &nid);
    }
    if (ok) {
        if (!st.visible) {
            nid.uVersion = NOTIFYICON_VERSION_4;
            Shell_NotifyIconW(NIM_SETVERSION, &nid);
        }
        st.visible = true;
        st.last_render_key = renderKey;
        st.last_tooltip = tooltip;
        st.current_icon = icon;
    }
}

HICON MultiSlotTrayManager::acquireIcon(
    const std::string& renderKey,
    int capacity,
    bool charging,
    bool offline,
    const std::string& deviceType) {
    auto it = icon_cache_.find(renderKey);
    if (it != icon_cache_.end()) return it->second;

    HICON h = nullptr;
    // PNG 素材仅有百分比和离线状态，在线但未上报时绘制独立的横线标记。
    if (!assets_root_.empty() && (capacity >= 0 || offline)) {
        std::filesystem::path subDir = light_taskbar_ ? L"tray-light" : L"tray";
        std::wstring fileName = buildTrayPngFilename(capacity, charging, offline, deviceType);
        h = loadPngAsIcon(std::filesystem::path(assets_root_) / subDir / fileName);
        if (!h && !deviceType.empty()) {
            // 若该设备类型缺专用图，回退通用电池图标
            h = loadPngAsIcon(std::filesystem::path(assets_root_) / subDir /
                              buildTrayPngFilename(capacity, charging, offline, ""));
        }
    }
    if (!h) {
        h = renderDynamicBatteryIcon(capacity, charging, offline, deviceType, light_taskbar_);
    }
    if (h) icon_cache_[renderKey] = h;
    return h;
}

HICON MultiSlotTrayManager::renderDynamicBatteryIcon(
    int capacity,
    bool charging,
    bool offline,
    const std::string& /*deviceType*/,
    bool lightTaskbar) {
    // 32x32 32bpp ARGB 清晰矢量电池数字徽章（高 DPI 锐利，自动适配浅/深任务栏配色）
    constexpr int S = 32;
    BITMAPV5HEADER bi = {};
    bi.bV5Size = sizeof(bi);
    bi.bV5Width = S;
    bi.bV5Height = -S;
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;

    void* bits = nullptr;
    HDC screenDc = GetDC(nullptr);
    HBITMAP colorBmp = CreateDIBSection(screenDc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &bits, nullptr, 0);
    HDC memDc = CreateCompatibleDC(screenDc);
    HGDIOBJ oldBmp = SelectObject(memDc, colorBmp);

    // 1. 清空为透明底
    if (bits) std::memset(bits, 0, S * S * 4);

    // 2. 选择颜色：遵循 BatteryHub 视觉色系（绿/琥珀/红 + 浅深色边框）
    COLORREF borderColor = lightTaskbar ? RGB(28, 30, 34) : RGB(242, 244, 248);
    COLORREF fillColor = RGB(47, 213, 160); // --ok
    if (offline || capacity < 0) fillColor = RGB(140, 145, 155);
    else if (charging) fillColor = RGB(56, 189, 248);
    else if (capacity <= 10) fillColor = RGB(255, 107, 102); // --bad
    else if (capacity <= 20) fillColor = RGB(245, 169, 58);  // --warn

    // 绘制竖向圆角电池外壳与顶部正极帽
    HPEN pen = CreatePen(PS_SOLID, 2, borderColor);
    HGDIOBJ oldPen = SelectObject(memDc, pen);
    HGDIOBJ oldBrush = SelectObject(memDc, GetStockObject(NULL_BRUSH));
    RoundRect(memDc, 6, 6, 26, 30, 5, 5);
    HBRUSH capBrush = CreateSolidBrush(borderColor);
    RECT capRect = {12, 2, 20, 6};
    FillRect(memDc, &capRect, capBrush);

    // 电池内部按百分比高度填充
    int clamped = std::clamp(capacity, 0, 100);
    int innerMaxH = 18;
    int fillH = (clamped * innerMaxH + 50) / 100;
    if (capacity < 0 && !offline) {
        HBRUSH dash = CreateSolidBrush(fillColor);
        RECT mark = {10, 16, 22, 20};
        FillRect(memDc, &mark, dash);
        DeleteObject(dash);
    } else if (fillH > 0) {
        HBRUSH fBrush = CreateSolidBrush(fillColor);
        RECT fRect = {9, 27 - fillH, 23, 27};
        FillRect(memDc, &fRect, fBrush);
        DeleteObject(fBrush);
    }

    DeleteObject(capBrush);
    SelectObject(memDc, oldBrush);
    SelectObject(memDc, oldPen);
    DeleteObject(pen);

    // 修正 GDI 绘制后 Alpha 通道（非零像素置 Alpha=255）
    if (bits) {
        auto* px = static_cast<uint32_t*>(bits);
        for (int i = 0; i < S * S; ++i) {
            if ((px[i] & 0x00FFFFFFu) != 0) {
                px[i] |= 0xFF000000u;
            }
        }
    }

    HBITMAP maskBmp = CreateBitmap(S, S, 1, 1, nullptr);
    ICONINFO ii = {};
    ii.fIcon = TRUE;
    ii.hbmColor = colorBmp;
    ii.hbmMask = maskBmp;
    HICON icon = CreateIconIndirect(&ii);

    SelectObject(memDc, oldBmp);
    DeleteDC(memDc);
    ReleaseDC(nullptr, screenDc);
    DeleteObject(colorBmp);
    DeleteObject(maskBmp);
    return icon;
}

} // namespace omnitool::tray

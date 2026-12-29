#include "TaskbarPerfBar.h"

#include <objidl.h>
#include <gdiplus.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "shcore.lib")

namespace omnitool::perf {

namespace {
constexpr wchar_t kWidgetClass[] = L"EisbarToolsDesktopWidget";
constexpr UINT_PTR kZOrderTimer = 102;
constexpr int kDragThreshold = 4;
constexpr float kVerticalPadding = 11.0f;
constexpr float kBatteryHeaderHeight = 18.0f;
constexpr float kBatteryRowHeight = 28.0f;
constexpr float kSectionGap = 12.0f;
constexpr float kPerfHeight = 44.0f;

enum MenuCmd : UINT {
    kCmdRefreshBat = 3001,
    kCmdOpenBattery = 3002,
    kCmdOpenPerf = 3003,
    kCmdSnapTopRight = 3004,
    kCmdToggleLock = 3005,
    kCmdHideWidget = 3006,
    kCmdMonitorBase = 3100, // 3100 + index
};

struct DesktopWidgetGdiplusGuard {
    ULONG_PTR token = 0;
    DesktopWidgetGdiplusGuard() {
        Gdiplus::GdiplusStartupInput input;
        Gdiplus::GdiplusStartup(&token, &input, nullptr);
    }
    ~DesktopWidgetGdiplusGuard() {
        if (token) Gdiplus::GdiplusShutdown(token);
    }
};

void ensureWidgetGdiplus() {
    static DesktopWidgetGdiplusGuard guard;
    (void)guard;
}

std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0) return {};
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), len);
    return out;
}

void addRoundedRectPath(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float r) {
    float d = r * 2.0f;
    if (d > w) d = w;
    if (d > h) d = h;
    if (d <= 0.5f) {
        path.AddRectangle(Gdiplus::RectF(x, y, w, h));
        return;
    }
    path.AddArc(x, y, d, d, 180.0f, 90.0f);
    path.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
    path.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
    path.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

Gdiplus::Color batteryColor(int cap, bool charging) {
    if (charging) return Gdiplus::Color(255, 52, 211, 153);
    if (cap <= 15) return Gdiplus::Color(255, 248, 113, 113);
    if (cap <= 30) return Gdiplus::Color(255, 251, 191, 36);
    return Gdiplus::Color(255, 56, 189, 248);
}

Gdiplus::Color perfColor(double pct) {
    if (pct >= 88.0) return Gdiplus::Color(255, 248, 113, 113);
    if (pct >= 70.0) return Gdiplus::Color(255, 251, 191, 36);
    return Gdiplus::Color(255, 52, 211, 153);
}

void drawDeviceGlyph(Gdiplus::Graphics& g, const std::string& type, float x, float y, float s, const Gdiplus::Color& ink) {
    Gdiplus::Pen pen(ink, 1.35f * s);
    pen.SetLineJoin(Gdiplus::LineJoinRound);
    pen.SetStartCap(Gdiplus::LineCapRound);
    pen.SetEndCap(Gdiplus::LineCapRound);

    if (type == "mouse") {
        Gdiplus::GraphicsPath p;
        addRoundedRectPath(p, x + 2.5f * s, y + 0.5f * s, 9.0f * s, 13.0f * s, 4.5f * s);
        g.DrawPath(&pen, &p);
        g.DrawLine(&pen, x + 7.0f * s, y + 3.5f * s, x + 7.0f * s, y + 6.5f * s);
    } else if (type == "headset") {
        g.DrawArc(&pen, x + 1.5f * s, y + 1.0f * s, 11.0f * s, 11.0f * s, 180.0f, 180.0f);
        Gdiplus::SolidBrush br(ink);
        g.FillRectangle(&br, x + 1.0f * s, y + 7.2f * s, 2.6f * s, 5.2f * s);
        g.FillRectangle(&br, x + 10.4f * s, y + 7.2f * s, 2.6f * s, 5.2f * s);
    } else if (type == "keyboard") {
        Gdiplus::GraphicsPath p;
        addRoundedRectPath(p, x + 0.5f * s, y + 3.0f * s, 13.0f * s, 8.2f * s, 1.8f * s);
        g.DrawPath(&pen, &p);
        g.DrawLine(&pen, x + 3.5f * s, y + 8.5f * s, x + 10.5f * s, y + 8.5f * s);
    } else if (type == "laptop") {
        Gdiplus::GraphicsPath p;
        addRoundedRectPath(p, x + 1.6f * s, y + 2.0f * s, 10.8f * s, 7.6f * s, 1.3f * s);
        g.DrawPath(&pen, &p);
        g.DrawLine(&pen, x + 0.4f * s, y + 11.4f * s, x + 13.6f * s, y + 11.4f * s);
    } else {
        Gdiplus::GraphicsPath p;
        addRoundedRectPath(p, x + 0.8f * s, y + 3.2f * s, 11.2f * s, 7.4f * s, 1.6f * s);
        g.DrawPath(&pen, &p);
        Gdiplus::SolidBrush br(ink);
        g.FillRectangle(&br, x + 12.2f * s, y + 5.4f * s, 1.6f * s, 3.0f * s);
    }
}

} // namespace

TaskbarPerfBar::TaskbarPerfBar() = default;

TaskbarPerfBar::~TaskbarPerfBar() {
    destroy();
}

std::vector<TaskbarPerfBar::MonitorSnap> TaskbarPerfBar::enumerateMonitors() {
    std::vector<MonitorSnap> list;
    EnumDisplayMonitors(
        nullptr,
        nullptr,
        [](HMONITOR hMon, HDC, LPRECT, LPARAM lp) -> BOOL {
            auto* out = reinterpret_cast<std::vector<MonitorSnap>*>(lp);
            MONITORINFO mi = {};
            mi.cbSize = sizeof(mi);
            if (GetMonitorInfoW(hMon, &mi)) {
                MonitorSnap snap;
                snap.hmon = hMon;
                snap.work = mi.rcWork;
                snap.full = mi.rcMonitor;
                snap.is_primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
                UINT dx = 96, dy = 96;
                if (SUCCEEDED(GetDpiForMonitor(hMon, MDT_EFFECTIVE_DPI, &dx, &dy)) && dx >= 96) {
                    snap.dpi = dx;
                }
                out->push_back(snap);
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&list));

    // 主显示器始终排在 0 号位，其余按屏幕左到右稳定排序
    std::sort(list.begin(), list.end(), [](const MonitorSnap& a, const MonitorSnap& b) {
        if (a.is_primary != b.is_primary) return a.is_primary > b.is_primary;
        if (a.full.left != b.full.left) return a.full.left < b.full.left;
        return a.full.top < b.full.top;
    });
    for (size_t i = 0; i < list.size(); ++i) {
        list[i].index = static_cast<int>(i);
    }
    return list;
}

bool TaskbarPerfBar::shouldBeVisible() const {
    return cfg_.show_perf || (cfg_.show_battery_pills && !batteries_.empty());
}

bool TaskbarPerfBar::queryLightMode() const {
    DWORD val = 0;
    DWORD sz = sizeof(val);
    LONG rc = RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"AppsUseLightTheme",
        RRF_RT_REG_DWORD,
        nullptr,
        &val,
        &sz);
    return (rc == ERROR_SUCCESS) && (val == 1);
}

size_t TaskbarPerfBar::visibleBatteryCount(int availableHeightPx) const {
    if (!cfg_.show_battery_pills || batteries_.empty()) return 0;
    const float fixedHeight = 2.0f * kVerticalPadding + kBatteryHeaderHeight +
                              (cfg_.show_perf ? kSectionGap + kPerfHeight : 0.0f);
    // 窗口尺寸取整到像素，绘制时允许半个像素的舍入误差。
    const float rowSpace = (static_cast<float>(availableHeightPx) + 0.5f) / dpi_scale_ - fixedHeight;
    const size_t limit = static_cast<size_t>((std::max)(1.0f, rowSpace / kBatteryRowHeight));
    return (std::min)(batteries_.size(), limit);
}

SIZE TaskbarPerfBar::computeDesiredSize(int availableHeightPx) const {
    const float logicalW = 224.0f;
    float logicalH = 2.0f * kVerticalPadding;

    const size_t batCount = visibleBatteryCount(availableHeightPx);
    if (batCount > 0) {
        logicalH += kBatteryHeaderHeight + static_cast<float>(batCount) * kBatteryRowHeight;
    }
    if (cfg_.show_perf) {
        if (batCount > 0) logicalH += kSectionGap;
        logicalH += kPerfHeight;
    }
    if (logicalH < 56.0f) logicalH = 56.0f;

    return {
        static_cast<LONG>(std::lround(logicalW * dpi_scale_)),
        static_cast<LONG>(std::lround(logicalH * dpi_scale_)),
    };
}

bool TaskbarPerfBar::create(const Config& cfg, Callbacks callbacks) {
    cfg_ = cfg;
    callbacks_ = std::move(callbacks);
    if (!shouldBeVisible()) {
        destroy();
        return true;
    }
    if (hwnd_) {
        repositionAndRender(true);
        return true;
    }

    ensureWidgetGdiplus();

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = wndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kWidgetClass;
    RegisterClassExW(&wc);

    // 关键：严禁 WS_EX_TOPMOST！仅挂桌面层之上、所有普通应用窗口之下（HWND_BOTTOM）
    hwnd_ = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
        kWidgetClass,
        L"EisbarTools Desktop Widget",
        WS_POPUP,
        0, 0, 224, 96,
        nullptr, nullptr, GetModuleHandleW(nullptr), this);
    if (!hwnd_) return false;

    INITCOMMONCONTROLSEX icc = {sizeof(icc), ICC_WIN95_CLASSES};
    InitCommonControlsEx(&icc);
    tooltip_hwnd_ = CreateWindowExW(
        WS_EX_NOACTIVATE,
        TOOLTIPS_CLASSW,
        nullptr,
        WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
        CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
        hwnd_, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (tooltip_hwnd_) {
        SendMessageW(tooltip_hwnd_, TTM_SETMAXTIPWIDTH, 0, 320);
        TOOLINFOW ti = {};
        ti.cbSize = sizeof(ti);
        ti.uFlags = TTF_SUBCLASS | TTF_IDISHWND;
        ti.hwnd = hwnd_;
        ti.uId = reinterpret_cast<UINT_PTR>(hwnd_);
        ti.lpszText = const_cast<wchar_t*>(L"EisbarTools 桌面状态卡片（右键切换显示器或吸附右上角）");
        SendMessageW(tooltip_hwnd_, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
    }

    repositionAndRender(true);
    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    SetWindowPos(hwnd_, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SetTimer(hwnd_, kZOrderTimer, 2000, nullptr);
    return true;
}

void TaskbarPerfBar::destroy() {
    if (tooltip_hwnd_) {
        DestroyWindow(tooltip_hwnd_);
        tooltip_hwnd_ = nullptr;
    }
    if (hwnd_) {
        KillTimer(hwnd_, kZOrderTimer);
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    hovered_ = false;
    tracking_leave_ = false;
    dragging_ = false;
}

void TaskbarPerfBar::updateConfig(const Config& cfg) {
    cfg_ = cfg;
    if (!shouldBeVisible()) {
        destroy();
        return;
    }
    if (!hwnd_) {
        create(cfg_, callbacks_);
    } else {
        repositionAndRender(true);
        updateTooltipText();
    }
}

void TaskbarPerfBar::onDisplayChanged() {
    if (hwnd_ && shouldBeVisible()) {
        repositionAndRender(true);
    }
}

void TaskbarPerfBar::updateMetrics(
    double physMemPct, double commitPct, double cpuPct,
    uint64_t physUsedMb, uint64_t physTotalMb,
    uint64_t commitUsedMb, uint64_t commitLimitMb,
    uint32_t processCount) {
    phys_pct_ = physMemPct;
    commit_pct_ = commitPct;
    cpu_pct_ = cpuPct;
    phys_used_mb_ = physUsedMb;
    phys_total_mb_ = physTotalMb;
    commit_used_mb_ = commitUsedMb;
    commit_limit_mb_ = commitLimitMb;
    process_count_ = processCount;
    if (hwnd_) {
        renderLayered();
        updateTooltipText();
    }
}

void TaskbarPerfBar::updateBatteries(const std::vector<TaskbarBatteryPill>& pills) {
    const size_t oldCount = batteries_.size();
    batteries_ = pills;
    if (!shouldBeVisible()) {
        destroy();
        return;
    }
    if (!hwnd_) {
        create(cfg_, callbacks_);
        return;
    }
    if (oldCount != batteries_.size()) {
        repositionAndRender(true);
    } else {
        renderLayered();
    }
    updateTooltipText();
}

void TaskbarPerfBar::updateTooltipText() {
    if (!tooltip_hwnd_ || !hwnd_) return;
    std::wstring tip = L"EisbarTools 桌面状态卡片（仅在桌面上层显示，不遮挡其他窗口）\r\n";
    if (cfg_.show_perf && phys_total_mb_ > 0 && commit_limit_mb_ > 0) {
        wchar_t buf[256] = {};
        swprintf_s(
            buf,
            L"物理内存：%.1f / %.1f GB (%.1f%%)\r\n"
            L"提交内存：%.1f / %.1f GB (%.1f%%)\r\n"
            L"CPU：%.1f%%  ·  进程：%u 个\r\n",
            phys_used_mb_ / 1024.0, phys_total_mb_ / 1024.0, phys_pct_,
            commit_used_mb_ / 1024.0, commit_limit_mb_ / 1024.0, commit_pct_,
            cpu_pct_, process_count_);
        tip += buf;
    }
    tip += L"左键查看详情 · 拖动可跨屏定位 · 右键切换目标显示器";

    TOOLINFOW ti = {};
    ti.cbSize = sizeof(ti);
    ti.uFlags = TTF_SUBCLASS | TTF_IDISHWND;
    ti.hwnd = hwnd_;
    ti.uId = reinterpret_cast<UINT_PTR>(hwnd_);
    ti.lpszText = const_cast<wchar_t*>(tip.c_str());
    SendMessageW(tooltip_hwnd_, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&ti));
}

void TaskbarPerfBar::clampToNearestWorkArea(int& x, int& y, int w, int h, int* outMonIdx) const {
    auto mons = enumerateMonitors();
    if (mons.empty()) return;
    POINT center = {x + w / 2, y + h / 2};
    HMONITOR nearest = MonitorFromPoint(center, MONITOR_DEFAULTTONEAREST);
    const MonitorSnap* chosen = &mons[0];
    for (const auto& m : mons) {
        if (m.hmon == nearest) {
            chosen = &m;
            break;
        }
    }
    const int margin = static_cast<int>(std::lround(10.0f * (static_cast<float>(chosen->dpi) / 96.0f)));
    x = std::clamp(x, static_cast<int>(chosen->work.left) + margin,
                   (std::max)(static_cast<int>(chosen->work.left) + margin, static_cast<int>(chosen->work.right) - w - margin));
    y = std::clamp(y, static_cast<int>(chosen->work.top) + margin,
                   (std::max)(static_cast<int>(chosen->work.top) + margin, static_cast<int>(chosen->work.bottom) - h - margin));
    if (outMonIdx) *outMonIdx = chosen->index;
}

void TaskbarPerfBar::repositionAndRender(bool forceRepaint) {
    if (!hwnd_ || dragging_) return;
    auto mons = enumerateMonitors();
    if (mons.empty()) return;

    int targetIdx = std::clamp(cfg_.monitor_index, 0, static_cast<int>(mons.size()) - 1);
    const MonitorSnap& mon = mons[static_cast<size_t>(targetIdx)];

    bool newLight = queryLightMode();
    float newScale = static_cast<float>(mon.dpi) / 96.0f;
    bool changed = (newLight != light_mode_) || (std::abs(newScale - dpi_scale_) > 0.01f);
    light_mode_ = newLight;
    dpi_scale_ = newScale;

    int margin = static_cast<int>(std::lround(16.0f * dpi_scale_));
    SIZE sz = computeDesiredSize(mon.work.bottom - mon.work.top - 2 * margin);
    int w = sz.cx;
    int h = sz.cy;

    int x = mon.work.right - w - margin;
    int y = mon.work.top + margin;
    if (cfg_.dock_mode == "custom" && cfg_.x >= 0 && cfg_.y >= 0) {
        x = cfg_.x;
        y = cfg_.y;
        clampToNearestWorkArea(x, y, w, h, nullptr);
    }

    RECT cur = {};
    GetWindowRect(hwnd_, &cur);
    bool geomChanged = (cur.left != x || cur.top != y || (cur.right - cur.left) != w || (cur.bottom - cur.top) != h);

    // 永远用 HWND_BOTTOM 保证贴在桌面上层、所有应用之下
    SetWindowPos(hwnd_, HWND_BOTTOM, x, y, w, h, SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    if (forceRepaint || geomChanged || changed) {
        renderLayered();
    }
}

void TaskbarPerfBar::renderLayered() {
    if (!hwnd_) return;
    RECT wr = {};
    GetWindowRect(hwnd_, &wr);
    int w = wr.right - wr.left;
    int h = wr.bottom - wr.top;
    if (w <= 8 || h <= 8) return;

    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HDC screenDc = GetDC(nullptr);
    HDC memDc = CreateCompatibleDC(screenDc);
    HBITMAP dib = CreateDIBSection(screenDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!memDc || !dib || !bits) {
        if (dib) DeleteObject(dib);
        if (memDc) DeleteDC(memDc);
        if (screenDc) ReleaseDC(nullptr, screenDc);
        return;
    }
    ZeroMemory(bits, static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
    HGDIOBJ oldBmp = SelectObject(memDc, dib);

    {
        Gdiplus::Graphics g(memDc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);

        const float s = dpi_scale_;
        const float radius = 12.0f * s;

        // 1. 精致半透明磨砂玻璃桌面卡片底板（深色/浅色主题自适应，兼容任意壁纸高对比可读）
        Gdiplus::GraphicsPath cardPath;
        addRoundedRectPath(cardPath, 1.0f, 1.0f, static_cast<float>(w) - 2.0f, static_cast<float>(h) - 2.0f, radius);

        const Gdiplus::Color cardBg = light_mode_
            ? Gdiplus::Color(hovered_ ? 236 : 214, 248, 250, 252)
            : Gdiplus::Color(hovered_ ? 232 : 206, 18, 22, 30);
        const Gdiplus::Color cardBorder = light_mode_
            ? Gdiplus::Color(hovered_ ? 52 : 34, 15, 23, 42)
            : Gdiplus::Color(hovered_ ? 62 : 38, 226, 238, 255);

        Gdiplus::SolidBrush bgBrush(cardBg);
        g.FillPath(&bgBrush, &cardPath);
        Gdiplus::Pen borderPen(cardBorder, 1.0f * s);
        g.DrawPath(&borderPen, &cardPath);

        const Gdiplus::Color titleInk = light_mode_
            ? Gdiplus::Color(220, 71, 85, 105)
            : Gdiplus::Color(210, 148, 163, 184);
        const Gdiplus::Color primaryInk = light_mode_
            ? Gdiplus::Color(255, 15, 23, 42)
            : Gdiplus::Color(255, 248, 250, 252);
        const Gdiplus::Color trackCol = light_mode_
            ? Gdiplus::Color(34, 15, 23, 42)
            : Gdiplus::Color(42, 255, 255, 255);

        Gdiplus::FontFamily family(L"Microsoft YaHei UI");
        Gdiplus::Font headerFont(&family, 10.5f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::Font nameFont(&family, 11.5f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::Font pctFont(&family, 11.8f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::Font smallFont(&family, 10.5f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);

        Gdiplus::StringFormat fmtLeft;
        fmtLeft.SetAlignment(Gdiplus::StringAlignmentNear);
        fmtLeft.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        fmtLeft.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
        fmtLeft.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);

        Gdiplus::StringFormat fmtRight;
        fmtRight.SetAlignment(Gdiplus::StringAlignmentFar);
        fmtRight.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        fmtRight.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);

        const float padX = 13.0f * s;
        float curY = kVerticalPadding * s;
        battery_section_bottom_px_ = 0.0f;

        // ── 区块 1：外设电量列表 ──
        const size_t batCount = visibleBatteryCount(h);
        if (batCount > 0) {
            Gdiplus::SolidBrush hdrBr(titleInk);
            Gdiplus::RectF rHdr(padX, curY, static_cast<float>(w) - padX * 2.0f, 15.0f * s);
            std::wstring heading = L"外设电量";
            if (batCount < batteries_.size()) {
                heading += L"  " + std::to_wstring(batCount) + L"/" + std::to_wstring(batteries_.size());
            }
            g.DrawString(heading.c_str(), -1, &headerFont, rHdr, &fmtLeft, &hdrBr);
            curY += kBatteryHeaderHeight * s;

            Gdiplus::SolidBrush nameBr(primaryInk);
            Gdiplus::SolidBrush trackBr(trackCol);
            for (size_t i = 0; i < batCount; ++i) {
                const auto& b = batteries_[i];
                const int cap = b.capacity;
                const bool reported = cap >= 0 && cap <= 100;

                // 设备线稿小图标
                drawDeviceGlyph(g, b.device_type, padX, curY + 2.0f * s, s, primaryInk);

                // 设备名称 + 右侧百分比
                const float nameX = padX + 19.0f * s;
                const float pctW = (reported ? 52.0f : 48.0f) * s;
                const float nameW = static_cast<float>(w) - nameX - padX - pctW - 4.0f * s;
                std::wstring wName = utf8ToWide(b.name);
                if (b.charging) wName += L" ⚡";
                Gdiplus::RectF rName(nameX, curY, nameW, 15.0f * s);
                g.DrawString(wName.c_str(), -1, &nameFont, rName, &fmtLeft, &nameBr);

                Gdiplus::RectF rPct(static_cast<float>(w) - padX - pctW, curY, pctW, 15.0f * s);
                if (!reported) {
                    g.DrawString(L"未上报", -1, &nameFont, rPct, &fmtRight, &hdrBr);
                    curY += kBatteryRowHeight * s;
                    continue;
                }

                const Gdiplus::Color col = batteryColor(cap, b.charging);
                wchar_t pctBuf[16] = {};
                swprintf_s(pctBuf, b.estimated ? L"≈%d%%" : L"%d%%", cap);
                Gdiplus::SolidBrush pctBr(cap <= 20 && !b.charging ? col : primaryInk);
                g.DrawString(pctBuf, -1, &pctFont, rPct, &fmtRight, &pctBr);

                // 精致圆角细进度条
                const float barY = curY + 18.0f * s;
                const float barW = static_cast<float>(w) - nameX - padX;
                const float barH = 3.5f * s;
                Gdiplus::GraphicsPath tp;
                addRoundedRectPath(tp, nameX, barY, barW, barH, barH * 0.5f);
                g.FillPath(&trackBr, &tp);

                const float fillW = (std::max)(4.0f * s, barW * (static_cast<float>(cap) / 100.0f));
                Gdiplus::GraphicsPath fp;
                addRoundedRectPath(fp, nameX, barY, fillW, barH, barH * 0.5f);
                Gdiplus::SolidBrush fillBr(col);
                g.FillPath(&fillBr, &fp);

                curY += kBatteryRowHeight * s;
            }
            battery_section_bottom_px_ = curY;
        }

        // ── 区块 2：可选系统性能监测（物理内存 / 提交内存 / CPU）──
        if (cfg_.show_perf) {
            if (batCount > 0) {
                curY += 3.0f * s;
                Gdiplus::Pen divPen(trackCol, 1.0f);
                g.DrawLine(&divPen, padX, curY, static_cast<float>(w) - padX, curY);
                curY += 8.0f * s;
            }

            const float colW = (static_cast<float>(w) - padX * 2.0f) / 3.0f;
            auto drawStat = [&](int idx, const wchar_t* label, double pct) {
                float x0 = padX + colW * static_cast<float>(idx);
                Gdiplus::SolidBrush lBr(titleInk);
                Gdiplus::RectF rL(x0, curY, colW, 14.0f * s);
                g.DrawString(label, -1, &smallFont, rL, &fmtLeft, &lBr);

                wchar_t vBuf[16] = {};
                swprintf_s(vBuf, L"%.0f%%", pct);
                Gdiplus::SolidBrush vBr(perfColor(pct));
                Gdiplus::RectF rV(x0, curY + 15.0f * s, colW, 18.0f * s);
                g.DrawString(vBuf, -1, &pctFont, rV, &fmtLeft, &vBr);
            };
            drawStat(0, L"内存", phys_pct_);
            drawStat(1, L"提交", commit_pct_);
            drawStat(2, L"CPU", cpu_pct_);
        }
    }

    POINT ptSrc = {0, 0};
    SIZE szWnd = {w, h};
    POINT ptDst = {wr.left, wr.top};
    BLENDFUNCTION bf = {};
    bf.BlendOp = AC_SRC_OVER;
    bf.SourceConstantAlpha = 255;
    bf.AlphaFormat = AC_SRC_ALPHA;
    UpdateLayeredWindow(hwnd_, screenDc, &ptDst, &szWnd, memDc, &ptSrc, 0, &bf, ULW_ALPHA);

    SelectObject(memDc, oldBmp);
    DeleteObject(dib);
    DeleteDC(memDc);
    ReleaseDC(nullptr, screenDc);
}

void TaskbarPerfBar::showContextMenu(POINT screenPt) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    if (cfg_.show_battery_pills) {
        AppendMenuW(menu, MF_STRING, kCmdRefreshBat, L"立即刷新外设电量");
        AppendMenuW(menu, MF_STRING, kCmdOpenBattery, L"打开外设电量设置");
    }
    if (cfg_.show_perf) {
        AppendMenuW(menu, MF_STRING, kCmdOpenPerf, L"打开性能守护详情");
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    // 多显示器切换子菜单
    auto mons = enumerateMonitors();
    if (mons.size() > 1) {
        HMENU sub = CreatePopupMenu();
        for (const auto& m : mons) {
            wchar_t label[96] = {};
            int mw = m.full.right - m.full.left;
            int mh = m.full.bottom - m.full.top;
            swprintf_s(label, L"显示器 %d%s (%dx%d)", m.index + 1, m.is_primary ? L" [主屏]" : L"", mw, mh);
            UINT flags = MF_STRING | (cfg_.monitor_index == m.index ? MF_CHECKED : 0);
            AppendMenuW(sub, flags, kCmdMonitorBase + static_cast<UINT>(m.index), label);
        }
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(sub), L"吸附到显示器");
    }

    AppendMenuW(menu, MF_STRING | (cfg_.dock_mode == "topRight" ? MF_CHECKED : 0),
                kCmdSnapTopRight, L"吸附回桌面右上角");
    AppendMenuW(menu, MF_STRING | (cfg_.locked ? MF_CHECKED : 0),
                kCmdToggleLock, L"锁定卡片位置");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdHideWidget, L"隐藏桌面状态卡片");

    SetForegroundWindow(hwnd_);
    UINT cmd = TrackPopupMenuEx(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
                                screenPt.x, screenPt.y, hwnd_, nullptr);
    DestroyMenu(menu);

    // 弹完菜单立即沉回桌面层（HWND_BOTTOM），绝不压在应用上方
    SetWindowPos(hwnd_, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);

    if (cmd >= kCmdMonitorBase && cmd < kCmdMonitorBase + 16) {
        int idx = static_cast<int>(cmd - kCmdMonitorBase);
        cfg_.monitor_index = idx;
        cfg_.dock_mode = "topRight";
        cfg_.x = -1;
        cfg_.y = -1;
        repositionAndRender(true);
        if (callbacks_.onLayoutChanged) callbacks_.onLayoutChanged("topRight", idx, -1, -1);
        return;
    }

    switch (cmd) {
        case kCmdRefreshBat:
            if (callbacks_.onRefreshBattery) callbacks_.onRefreshBattery();
            break;
        case kCmdOpenBattery:
            if (callbacks_.onClickBattery) callbacks_.onClickBattery(screenPt);
            break;
        case kCmdOpenPerf:
            if (callbacks_.onClickPerf) callbacks_.onClickPerf();
            break;
        case kCmdSnapTopRight:
            cfg_.dock_mode = "topRight";
            cfg_.x = -1;
            cfg_.y = -1;
            repositionAndRender(true);
            if (callbacks_.onLayoutChanged) callbacks_.onLayoutChanged("topRight", cfg_.monitor_index, -1, -1);
            break;
        case kCmdToggleLock:
            cfg_.locked = !cfg_.locked;
            if (callbacks_.onLockToggled) callbacks_.onLockToggled(cfg_.locked);
            break;
        case kCmdHideWidget:
            if (callbacks_.onHideRequested) callbacks_.onHideRequested();
            break;
        default:
            break;
    }
}

LRESULT CALLBACK TaskbarPerfBar::wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    auto* self = reinterpret_cast<TaskbarPerfBar*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_SYSCOMMAND:
            // 防止 Win+D 最小化卡片
            if ((wp & 0xFFF0) == SC_MINIMIZE) return 0;
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_WINDOWPOSCHANGING: {
            // 铁律：永远锚定在桌面之上、所有其他应用窗口之下（HWND_BOTTOM）
            auto* wpos = reinterpret_cast<WINDOWPOS*>(lp);
            if (wpos) {
                wpos->hwndInsertAfter = HWND_BOTTOM;
                wpos->flags &= ~SWP_NOZORDER;
            }
            return 0;
        }
        case WM_DISPLAYCHANGE:
        case WM_SETTINGCHANGE:
            self->repositionAndRender(true);
            return 0;
        case WM_TIMER:
            if (wp == kZOrderTimer && !self->dragging_) {
                SetWindowPos(hwnd, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                bool curLight = self->queryLightMode();
                if (curLight != self->light_mode_) {
                    self->light_mode_ = curLight;
                    self->renderLayered();
                }
            }
            return 0;
        case WM_MOUSEMOVE: {
            if (!self->tracking_leave_) {
                TRACKMOUSEEVENT tme = {sizeof(tme), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&tme);
                self->tracking_leave_ = true;
            }
            if (!self->hovered_) {
                self->hovered_ = true;
                self->renderLayered();
            }
            if (self->dragging_ && !self->cfg_.locked) {
                POINT cur = {};
                GetCursorPos(&cur);
                int dx = cur.x - self->drag_start_cursor_.x;
                int dy = cur.y - self->drag_start_cursor_.y;
                if (std::abs(dx) > kDragThreshold || std::abs(dy) > kDragThreshold) {
                    self->moved_beyond_ = true;
                }
                if (self->moved_beyond_) {
                    RECT r = {};
                    GetWindowRect(hwnd, &r);
                    int w = r.right - r.left;
                    int h = r.bottom - r.top;
                    int nx = self->drag_start_win_.x + dx;
                    int ny = self->drag_start_win_.y + dy;
                    self->clampToNearestWorkArea(nx, ny, w, h, nullptr);
                    SetWindowPos(hwnd, HWND_BOTTOM, nx, ny, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
                }
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            self->tracking_leave_ = false;
            if (self->hovered_) {
                self->hovered_ = false;
                self->renderLayered();
            }
            return 0;
        case WM_LBUTTONDOWN:
            self->dragging_ = true;
            self->moved_beyond_ = false;
            GetCursorPos(&self->drag_start_cursor_);
            {
                RECT r = {};
                GetWindowRect(hwnd, &r);
                self->drag_start_win_ = {r.left, r.top};
            }
            SetCapture(hwnd);
            return 0;
        case WM_LBUTTONUP:
            if (self->dragging_) {
                ReleaseCapture();
                self->dragging_ = false;
                if (!self->moved_beyond_) {
                    POINT cur = {};
                    GetCursorPos(&cur);
                    RECT wr = {};
                    GetWindowRect(hwnd, &wr);
                    const float localY = static_cast<float>(cur.y - wr.top);
                    const bool clickedBat = self->cfg_.show_battery_pills && !self->batteries_.empty() &&
                        (!self->cfg_.show_perf || localY <= self->battery_section_bottom_px_);
                    if (clickedBat && self->callbacks_.onClickBattery) {
                        self->callbacks_.onClickBattery(cur);
                    } else if (self->callbacks_.onClickPerf) {
                        self->callbacks_.onClickPerf();
                    }
                } else if (!self->cfg_.locked) {
                    RECT r = {};
                    GetWindowRect(hwnd, &r);
                    int nx = r.left, ny = r.top;
                    int monIdx = self->cfg_.monitor_index;
                    self->clampToNearestWorkArea(nx, ny, r.right - r.left, r.bottom - r.top, &monIdx);

                    // 拖近所在显示器右上角 28px 内自动磁吸回 topRight 模式（多屏切分辨率时稳稳贴右上角）
                    auto mons = enumerateMonitors();
                    bool snappedTopRight = false;
                    if (monIdx >= 0 && monIdx < static_cast<int>(mons.size())) {
                        const auto& m = mons[static_cast<size_t>(monIdx)];
                        int margin = static_cast<int>(std::lround(16.0f * (static_cast<float>(m.dpi) / 96.0f)));
                        int trX = m.work.right - (r.right - r.left) - margin;
                        int trY = m.work.top + margin;
                        if (std::abs(nx - trX) <= 28 && std::abs(ny - trY) <= 28) {
                            snappedTopRight = true;
                            self->cfg_.dock_mode = "topRight";
                            self->cfg_.monitor_index = monIdx;
                            self->cfg_.x = -1;
                            self->cfg_.y = -1;
                            self->repositionAndRender(true);
                        }
                    }
                    if (!snappedTopRight) {
                        self->cfg_.dock_mode = "custom";
                        self->cfg_.monitor_index = monIdx;
                        self->cfg_.x = nx;
                        self->cfg_.y = ny;
                    }
                    if (self->callbacks_.onLayoutChanged) {
                        self->callbacks_.onLayoutChanged(self->cfg_.dock_mode, self->cfg_.monitor_index,
                                                         self->cfg_.x, self->cfg_.y);
                    }
                }
            }
            return 0;
        case WM_RBUTTONUP: {
            POINT pt = {};
            GetCursorPos(&pt);
            self->showContextMenu(pt);
            return 0;
        }
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

} // namespace omnitool::perf

#include "ScreenMagnifierEngine.h"

#include <magnification.h>
#include <algorithm>
#include <cmath>

#pragma comment(lib, "magnification.lib")

namespace omnitool::magnifier {

namespace {
constexpr wchar_t kMagHostClass[] = L"OmniToolMagnifierHost";
constexpr UINT_PTR kTimerId = 1;
} // namespace

ScreenMagnifierEngine::ScreenMagnifierEngine() = default;

ScreenMagnifierEngine::~ScreenMagnifierEngine() {
    shutdown();
}

void ScreenMagnifierEngine::updateConfig(const MagnifierConfig& cfg) {
    cfg_ = cfg;
    cfg_.zoom_factor = std::clamp(cfg_.zoom_factor, 1.5f, 6.0f);
    cfg_.lens_width = std::clamp(cfg_.lens_width, 160, 900);
    cfg_.lens_height = std::clamp(cfg_.lens_height, 120, 600);
    if (active_.load()) {
        applyTransformAndSource();
    }
}

bool ScreenMagnifierEngine::initialize() {
    if (mag_inited_) return true;
    if (!MagInitialize()) return false;
    mag_inited_ = true;

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = hostWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kMagHostClass;
    RegisterClassExW(&wc);

    host_hwnd_ = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE,
        kMagHostClass,
        L"",
        WS_POPUP,
        0, 0, cfg_.lens_width, cfg_.lens_height,
        nullptr, nullptr, GetModuleHandleW(nullptr), this);
    if (!host_hwnd_) {
        shutdown();
        return false;
    }
    SetLayeredWindowAttributes(host_hwnd_, 0, 255, LWA_ALPHA);

    mag_hwnd_ = CreateWindowW(
        WC_MAGNIFIERW,
        L"OmniToolMag",
        WS_CHILD | WS_VISIBLE | MS_SHOWMAGNIFIEDCURSOR,
        0, 0, cfg_.lens_width, cfg_.lens_height,
        host_hwnd_, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!mag_hwnd_) {
        shutdown();
        return false;
    }
    HWND excludeList[1] = {host_hwnd_};
    MagSetWindowFilterList(mag_hwnd_, MW_FILTERMODE_EXCLUDE, 1, excludeList);
    return true;
}

void ScreenMagnifierEngine::shutdown() {
    stop();
    if (mag_hwnd_) {
        DestroyWindow(mag_hwnd_);
        mag_hwnd_ = nullptr;
    }
    if (host_hwnd_) {
        DestroyWindow(host_hwnd_);
        host_hwnd_ = nullptr;
    }
    if (mag_inited_) {
        MagUninitialize();
        mag_inited_ = false;
    }
}

void ScreenMagnifierEngine::startAtCursor() {
    if (!cfg_.enabled) return;
    if (!mag_inited_ && !initialize()) return;
    active_.store(true);
    applyTransformAndSource();
    ShowWindow(host_hwnd_, SW_SHOWNOACTIVATE);
    SetTimer(host_hwnd_, kTimerId, 16, nullptr);
}

void ScreenMagnifierEngine::stop() {
    active_.store(false);
    if (host_hwnd_) {
        KillTimer(host_hwnd_, kTimerId);
        ShowWindow(host_hwnd_, SW_HIDE);
    }
}

void ScreenMagnifierEngine::updatePosition() {
    if (!active_.load() || !host_hwnd_ || !mag_hwnd_) return;
    applyTransformAndSource();
}

void ScreenMagnifierEngine::applyTransformAndSource() {
    if (!host_hwnd_ || !mag_hwnd_) return;
    POINT pt = {};
    GetCursorPos(&pt);

    int w = cfg_.lens_width;
    int h = cfg_.lens_height;
    int x = pt.x - w / 2;
    int y = pt.y - h / 2;

    SetWindowPos(host_hwnd_, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    SetWindowPos(mag_hwnd_, nullptr, 0, 0, w, h, SWP_NOZORDER | SWP_NOACTIVATE);

    MAGTRANSFORM mat = {};
    mat.v[0][0] = cfg_.zoom_factor;
    mat.v[1][1] = cfg_.zoom_factor;
    mat.v[2][2] = 1.0f;
    MagSetWindowTransform(mag_hwnd_, &mat);

    int srcW = (std::max)(16, static_cast<int>(std::lround(w / cfg_.zoom_factor)));
    int srcH = (std::max)(16, static_cast<int>(std::lround(h / cfg_.zoom_factor)));
    RECT srcRect = {pt.x - srcW / 2, pt.y - srcH / 2, pt.x + srcW / 2, pt.y + srcH / 2};
    MagSetWindowSource(mag_hwnd_, srcRect);
    InvalidateRect(mag_hwnd_, nullptr, FALSE);
}

LRESULT CALLBACK ScreenMagnifierEngine::hostWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    auto* self = reinterpret_cast<ScreenMagnifierEngine*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_TIMER && wp == kTimerId && self && self->active_.load()) {
        self->applyTransformAndSource();
        return 0;
    }
    if (msg == WM_NCHITTEST) return HTTRANSPARENT;
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace omnitool::magnifier

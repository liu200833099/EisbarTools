#include "omni/DesktopPet.h"
#include <objidl.h>
#include <gdiplus.h>
#include <windowsx.h>
#include <algorithm>

namespace tools3000::omni {

void DesktopPet::show(int percent) {
    percent = std::clamp(percent, 50, 200);
    if (hwnd_ && scale_ == percent && IsWindowVisible(hwnd_)) return;
    scale_ = percent;
    if (!hwnd_) {
        Gdiplus::GdiplusStartupInput input;
        if (Gdiplus::GdiplusStartup(&gdiplus_, &input, nullptr) != Gdiplus::Ok) return;
        static const ATOM atom = [] {
            WNDCLASSW wc{};
            wc.lpfnWndProc = wndProc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.lpszClassName = L"EisbarToolsDesktopPet";
            return RegisterClassW(&wc);
        }();
        RECT r{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &r, 0);
        if (atom) hwnd_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
            MAKEINTATOM(atom), L"Desktop Pet", WS_POPUP, r.right - 220 * percent / 100 - 24,
            r.bottom - 190 * percent / 100 - 24, 1, 1, nullptr, nullptr, GetModuleHandleW(nullptr), this);
        if (!hwnd_) { hide(); return; }
        GetCursorPos(&cursor_);
    }
    layout();
    if (!pixels_) { hide(); return; }
    render();
    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
}

void DesktopPet::suspend() {
    if (!hwnd_) return;
    if (GetCapture() == hwnd_) ReleaseCapture();
    KillTimer(hwnd_, 1);
    animating_ = false;
    keyEnd_ = moveEnd_ = clickEnd_ = 0;
    ShowWindow(hwnd_, SW_HIDE);
}

void DesktopPet::hide() {
    if (hwnd_) {
        suspend();
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    releaseSurface();
    if (gdiplus_) Gdiplus::GdiplusShutdown(gdiplus_);
    gdiplus_ = 0;
}

void DesktopPet::releaseSurface() {
    if (dc_) DeleteDC(dc_);
    if (dib_) DeleteObject(dib_);
    dc_ = nullptr;
    dib_ = nullptr;
    pixels_ = nullptr;
}

void DesktopPet::layout() {
    releaseSurface();
    size_ = {220 * scale_ / 100, 190 * scale_ / 100};
    RECT r{};
    GetWindowRect(hwnd_, &r);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &mi);
    const auto& work = mi.rcWork;
    SetWindowPos(hwnd_, nullptr, std::max(work.left, std::min(r.left, work.right - size_.cx)),
        std::max(work.top, std::min(r.top, work.bottom - size_.cy)), size_.cx, size_.cy,
        SWP_NOACTIVATE | SWP_NOZORDER);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = size_.cx;
    bi.bmiHeader.biHeight = -size_.cy;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    dc_ = CreateCompatibleDC(nullptr);
    dib_ = CreateDIBSection(dc_, &bi, DIB_RGB_COLORS, &pixels_, nullptr, 0);
    if (!dc_ || !dib_ || !SelectObject(dc_, dib_)) releaseSurface();
}

void DesktopPet::render() {
    if (!pixels_) return;
    using namespace Gdiplus;
    Bitmap bitmap(size_.cx, size_.cy, size_.cx * 4, PixelFormat32bppPARGB, static_cast<BYTE*>(pixels_));
    Graphics g(&bitmap);
    g.Clear(Color(0, 0, 0, 0));
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.ScaleTransform(scale_ / 100.f, scale_ / 100.f);
    SolidBrush fur(Color(245, 249, 252)), paw(Color(213, 229, 241)), pink(Color(246, 164, 174));
    SolidBrush dark(Color(41, 54, 69)), mint(Color(123, 225, 202)), white(Color(255, 255, 255));
    const auto now = GetTickCount64();
    const int tap = now < keyEnd_ ? 10 : 0;
    const int bob = tap / 3;
    for (int x : {52, 128}) {
        g.FillEllipse(&paw, x, 24 + bob, 40, 40);
        g.FillEllipse(&pink, x + 8, 32 + bob, 24, 24);
    }
    g.FillEllipse(&fur, 42, 37 + bob, 136, 118);
    for (int x : {76, 136}) {
        g.FillEllipse(&dark, x, 83 + bob, 8, 11);
        g.FillEllipse(&pink, x - 5, 98 + bob, 18, 7);
    }
    g.FillEllipse(&white, 83, 94 + bob, 54, 33);
    g.FillEllipse(&dark, 103, 99 + bob, 14, 10);
    g.FillRectangle(&dark, 21, 143, 145, 31);
    for (int i = 0; i < 14; ++i) {
        const bool pressed = tap && i == (left_ ? 9 : 12);
        g.FillRectangle(pressed ? &pink : &mint, 26 + i % 7 * 20, 148 + i / 7 * 12, 15, 8);
    }
    const bool mouse = now < moveEnd_ || now < clickEnd_;
    int x = 176, y = 130;
    if (mouse) {
        POINT p{};
        if (GetCursorPos(&p)) {
            x += std::clamp(p.x - cursor_.x, -9L, 9L);
            y += std::clamp(p.y - cursor_.y, -8L, 8L);
            cursor_ = p;
        }
    }
    g.FillEllipse(&dark, x, y, 30, 43);
    g.FillRectangle(&mint, x + 13, y + 6, 4, 10);
    g.FillEllipse(&paw, 52, 127 + (left_ ? tap : 0), 40, 24);
    if (mouse) g.FillEllipse(&paw, x - 16, y - (now < clickEnd_ ? 3 : 12), 40, 24);
    else g.FillEllipse(&paw, 119, 127 + (left_ ? 0 : tap), 40, 24);
    g.Flush(FlushIntentionSync);
    POINT origin{};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(hwnd_, nullptr, nullptr, &size_, dc_, &origin, 0, &blend, ULW_ALPHA);
}

void DesktopPet::startAnimation() {
    if (!animating_) animating_ = SetTimer(hwnd_, 1, 40, nullptr) != 0;
}

void DesktopPet::onKey() {
    if (!hwnd_) return;
    keyEnd_ = GetTickCount64() + 140;
    left_ = !left_;
    startAnimation();
}

void DesktopPet::onMouseMove() {
    if (!hwnd_) return;
    moveEnd_ = GetTickCount64() + 180;
    startAnimation();
}

void DesktopPet::onMouseClick() {
    if (!hwnd_) return;
    clickEnd_ = GetTickCount64() + 140;
    startAnimation();
}

LRESULT CALLBACK DesktopPet::wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) SetWindowLongPtrW(hwnd, GWLP_USERDATA,
        reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
    auto* self = reinterpret_cast<DesktopPet*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
    switch (msg) {
    case WM_TIMER: {
        if (!self->animating_) return 0;
        const auto now = GetTickCount64();
        self->render();
        if (now >= self->keyEnd_ && now >= self->moveEnd_ && now >= self->clickEnd_) {
            KillTimer(hwnd, 1);
            self->animating_ = false;
        }
        return 0;
    }
    case WM_LBUTTONDOWN:
        self->grab_ = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        SetCapture(hwnd);
        return 0;
    case WM_MOUSEMOVE:
        if (GetCapture() == hwnd && (wp & MK_LBUTTON)) {
            RECT r{};
            GetWindowRect(hwnd, &r);
            SetWindowPos(hwnd, nullptr, r.left + GET_X_LPARAM(lp) - self->grab_.x,
                r.top + GET_Y_LPARAM(lp) - self->grab_.y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER);
        }
        return 0;
    case WM_LBUTTONUP:
        if (GetCapture() == hwnd) ReleaseCapture();
        return 0;
    case WM_CLOSE:
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace tools3000::omni

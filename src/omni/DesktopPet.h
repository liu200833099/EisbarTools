#pragma once

#include <windows.h>

namespace tools3000::omni {

// All window and drawing operations run on the host's UI thread.
class DesktopPet {
public:
    DesktopPet() = default;
    DesktopPet(const DesktopPet&) = delete;
    DesktopPet& operator=(const DesktopPet&) = delete;
    ~DesktopPet() { hide(); }

    void show(int scalePercent);
    void suspend();
    void hide();
    void onKey();
    void onMouseMove();
    void onMouseClick();

private:
    static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    void layout();
    void render();
    void startAnimation();
    void releaseSurface();

    HWND hwnd_ = nullptr;
    ULONG_PTR gdiplus_ = 0;
    HDC dc_ = nullptr;
    HBITMAP dib_ = nullptr;
    void* pixels_ = nullptr;
    SIZE size_{};
    int scale_ = 100;
    POINT grab_{};
    ULONGLONG keyEnd_ = 0, moveEnd_ = 0, clickEnd_ = 0;
    POINT cursor_{};
    bool left_ = false;
    bool animating_ = false;
};

} // namespace tools3000::omni

#pragma once

#include <atomic>
#include <windows.h>

namespace omnitool::magnifier {

/// 屏幕放大镜配置（融合自 MyTool ScreenMagnifier.cs）
struct MagnifierConfig {
    bool enabled = false;
    float zoom_factor = 2.0f;   // 1.5x ~ 6.0x
    int lens_width = 360;
    int lens_height = 240;
    bool trigger_on_middle_mouse = true;
};

/// 原生 Win32 Magnification API 鼠标跟随放大镜（鼠标穿透 + WS_EX_NOACTIVATE 不抢焦点）
/// 不自行安装 WH_MOUSE_LL 钩子，由宿主统一输入分发器调用 onMiddleButtonDown/Up/MouseMove，
/// 彻底避免与 Tools3000 鼠标手势钩子冲突。
class ScreenMagnifierEngine {
public:
    ScreenMagnifierEngine();
    ~ScreenMagnifierEngine();

    bool initialize();
    void shutdown();

    void updateConfig(const MagnifierConfig& cfg);
    MagnifierConfig config() const { return cfg_; }

    /// 由统一鼠标分发链触发（必须在 UI 消息线程或通过 PostMessage 转发）
    void startAtCursor();
    void stop();
    void updatePosition();

    bool isActive() const { return active_.load(); }

private:
    static LRESULT CALLBACK hostWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    void applyTransformAndSource();

    MagnifierConfig cfg_;
    bool mag_inited_ = false;
    std::atomic<bool> active_{false};
    HWND host_hwnd_ = nullptr;
    HWND mag_hwnd_ = nullptr;
};

} // namespace omnitool::magnifier

#pragma once

#include <functional>
#include <string>
#include <windows.h>

namespace omnitool::system_auto {

enum class ConfirmPopupPosition {
    ScreenCenter = 0,
    BottomRight = 1,
};

enum class ConfirmResult {
    Execute = 0,
    Cancel = 1,
};

/// 不抢焦点倒计时确认窗（WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_TOOLWINDOW）
/// 对应 MyTool ConfirmForm.cs：支持主屏中心 / 右下角气泡两种位置，三个出口：
/// 立即执行 / 取消 / 倒计时结束自动执行；窗口异常关闭兜底回调 Cancel，绝不挂起调度器。
class NonActivatingConfirmDialog {
public:
    static void showAsync(
        const std::wstring& title,
        const std::wstring& message,
        int countdownSeconds,
        ConfirmPopupPosition pos,
        std::function<void(ConfirmResult)> onDone);
};

} // namespace omnitool::system_auto

#include "NonActivatingConfirmDialog.h"

#include <dwmapi.h>
#include <algorithm>
#include <memory>

namespace omnitool::system_auto {

namespace {

constexpr wchar_t kConfirmClass[] = L"OmniToolNonActivatingConfirm";
constexpr UINT_PTR kTickTimer = 1;
constexpr int kBtnExecId = 1001;
constexpr int kBtnCancelId = 1002;

struct DialogState {
    std::wstring title;
    std::wstring message;
    int remaining_sec = 5;
    ConfirmPopupPosition pos = ConfirmPopupPosition::ScreenCenter;
    std::function<void(ConfirmResult)> on_done;
    bool finished = false;
    HWND btn_exec = nullptr;
    HWND btn_cancel = nullptr;

    void finish(HWND hwnd, ConfirmResult res) {
        if (finished) return;
        finished = true;
        KillTimer(hwnd, kTickTimer);
        auto cb = std::move(on_done);
        DestroyWindow(hwnd);
        if (cb) cb(res);
    }
};

LRESULT CALLBACK confirmWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    auto* st = reinterpret_cast<DialogState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!st) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_TIMER:
            if (wp == kTickTimer && !st->finished) {
                st->remaining_sec--;
                if (st->remaining_sec <= 0) {
                    st->finish(hwnd, ConfirmResult::Execute);
                } else {
                    std::wstring txt = L"立即执行 (" + std::to_wstring(st->remaining_sec) + L"s)";
                    if (st->btn_exec) SetWindowTextW(st->btn_exec, txt.c_str());
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            return 0;
        case WM_COMMAND: {
            int id = LOWORD(wp);
            if (id == kBtnExecId) st->finish(hwnd, ConfirmResult::Execute);
            else if (id == kBtnCancelId) st->finish(hwnd, ConfirmResult::Cancel);
            return 0;
        }
        case WM_PAINT: {
            PAINTSTRUCT ps = {};
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc = {};
            GetClientRect(hwnd, &rc);
            HBRUSH bg = CreateSolidBrush(RGB(30, 32, 38));
            FillRect(hdc, &rc, bg);
            DeleteObject(bg);
            HPEN pen = CreatePen(PS_SOLID, 1, RGB(68, 74, 88));
            HGDIOBJ oldPen = SelectObject(hdc, pen);
            HGDIOBJ oldBrush = SelectObject(hdc, GetStockObject(NULL_BRUSH));
            Rectangle(hdc, 0, 0, rc.right, rc.bottom);
            SelectObject(hdc, oldBrush);
            SelectObject(hdc, oldPen);
            DeleteObject(pen);

            SetBkMode(hdc, TRANSPARENT);
            HFONT fTitle = CreateFontW(-16, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                                       DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Microsoft YaHei UI");
            HFONT fBody = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                      DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Microsoft YaHei UI");
            HGDIOBJ oldFont = SelectObject(hdc, fTitle);
            SetTextColor(hdc, RGB(242, 245, 250));
            RECT rt = {18, 14, rc.right - 18, 40};
            DrawTextW(hdc, st->title.c_str(), -1, &rt, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

            SelectObject(hdc, fBody);
            SetTextColor(hdc, RGB(188, 195, 208));
            RECT rm = {18, 44, rc.right - 18, 92};
            DrawTextW(hdc, st->message.c_str(), -1, &rm, DT_LEFT | DT_WORDBREAK);

            SelectObject(hdc, oldFont);
            DeleteObject(fTitle);
            DeleteObject(fBody);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_NCDESTROY: {
            if (!st->finished) {
                st->finished = true;
                if (st->on_done) st->on_done(ConfirmResult::Cancel);
            }
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            delete st;
            return 0;
        }
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

} // namespace

void NonActivatingConfirmDialog::showAsync(
    const std::wstring& title,
    const std::wstring& message,
    int countdownSeconds,
    ConfirmPopupPosition pos,
    std::function<void(ConfirmResult)> onDone) {
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = confirmWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kConfirmClass;
    RegisterClassExW(&wc);

    int secs = (std::max)(1, countdownSeconds);
    auto* st = new DialogState{title, message, secs, pos, std::move(onDone), false, nullptr, nullptr};

    int w = (pos == ConfirmPopupPosition::ScreenCenter) ? 380 : 330;
    int h = 148;
    RECT work = {};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    int x = (pos == ConfirmPopupPosition::ScreenCenter)
                ? (work.left + (work.right - work.left - w) / 2)
                : (work.right - w - 16);
    int y = (pos == ConfirmPopupPosition::ScreenCenter)
                ? (work.top + (work.bottom - work.top - h) / 2)
                : (work.bottom - h - 16);

    HWND hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kConfirmClass,
        title.c_str(),
        WS_POPUP,
        x, y, w, h,
        nullptr, nullptr, GetModuleHandleW(nullptr), st);
    if (!hwnd) {
        auto cb = std::move(st->on_done);
        delete st;
        if (cb) cb(ConfirmResult::Cancel);
        return;
    }

    // Win11 圆角
    int corner = 2; // DWMWCP_ROUND
    DwmSetWindowAttribute(hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &corner, sizeof(corner));

    std::wstring execText = L"立即执行 (" + std::to_wstring(secs) + L"s)";
    st->btn_exec = CreateWindowW(L"BUTTON", execText.c_str(), WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                 w - 226, h - 42, 116, 30, hwnd,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(kBtnExecId)),
                                 GetModuleHandleW(nullptr), nullptr);
    st->btn_cancel = CreateWindowW(L"BUTTON", L"取消", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                   w - 102, h - 42, 84, 30, hwnd,
                                   reinterpret_cast<HMENU>(static_cast<INT_PTR>(kBtnCancelId)),
                                   GetModuleHandleW(nullptr), nullptr);

    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    SetTimer(hwnd, kTickTimer, 1000, nullptr);
}

} // namespace omnitool::system_auto

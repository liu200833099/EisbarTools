#pragma once

// Native integration tests share the interactive desktop with installed apps.
// Only inspect or close windows created by this test process.
inline HWND findCaptureTestWindow(const wchar_t* windowClass) {
    struct Search {
        const wchar_t* windowClass;
        DWORD processId;
        HWND found = nullptr;
    } search{windowClass, GetCurrentProcessId()};
    EnumWindows([](HWND hwnd, LPARAM value) -> BOOL {
        auto& search = *reinterpret_cast<Search*>(value);
        DWORD processId = 0;
        GetWindowThreadProcessId(hwnd, &processId);
        if (processId != search.processId) return TRUE;
        wchar_t name[256]{};
        GetClassNameW(hwnd, name, static_cast<int>(std::size(name)));
        if (wcscmp(name, search.windowClass) != 0) return TRUE;
        search.found = hwnd;
        return FALSE;
    }, reinterpret_cast<LPARAM>(&search));
    return search.found;
}

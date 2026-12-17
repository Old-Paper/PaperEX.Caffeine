#include <windows.h>
#include <shellapi.h>
#include <cwchar>
#include "VirtualDisplay.h"

namespace {
constexpr UINT trayMessage = WM_APP + 1;
constexpr UINT startupVirtualMessage = WM_APP + 2;
constexpr UINT trayId = 1;
constexpr int hotkeyId = 4510;
constexpr auto title = L"PaperEX.Caffeine";
constexpr auto windowClass = L"PaperEX.Caffeine.2.Tray";
constexpr auto mutexName = L"Local\\PaperEX.Caffeine.SingleInstance";
constexpr UINT hotkeyModifiers = MOD_CONTROL | MOD_ALT | MOD_NOREPEAT;
constexpr UINT hotkeyCode = VK_F10;
enum class Mode { normal, screenOn, allowDisplayOff };
enum Command : UINT { normal = 100, screenOn, displayOff, virtualOn, virtualOff, quit };
Mode mode = Mode::normal;
UINT taskbarCreated{};
bool hotkeyRegistered{};
bool virtualOwned{};

constexpr EXECUTION_STATE powerFlags(Mode m) {
    return ES_CONTINUOUS |
        (m == Mode::normal ? 0 : ES_SYSTEM_REQUIRED) |
        (m == Mode::screenOn ? ES_DISPLAY_REQUIRED : 0);
}
constexpr const wchar_t* modeLabel(Mode m) {
    return m == Mode::screenOn ? L"不休眠，屏幕常亮" :
        m == Mode::allowDisplayOff ? L"不休眠，允许熄屏" : L"正常（遵循系统设置）";
}

NOTIFYICONDATAW trayData(HWND hwnd) {
    NOTIFYICONDATAW n{};
    n.cbSize = sizeof(n);
    n.hWnd = hwnd;
    n.uID = trayId;
    return n;
}

void updateTray(HWND hwnd, bool add) {
    auto n = trayData(hwnd);
    n.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    n.uCallbackMessage = trayMessage;
    n.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1));
    if (!n.hIcon) n.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    swprintf_s(n.szTip, L"%s · %s%s", title, modeLabel(mode), virtualOwned ? L" · 虚拟屏已开" : L"");
    Shell_NotifyIconW(add ? NIM_ADD : NIM_MODIFY, &n);
}

void showError(HWND hwnd, const wchar_t* message) {
    auto n = trayData(hwnd);
    n.uFlags = NIF_INFO;
    n.dwInfoFlags = NIIF_WARNING;
    wcsncpy_s(n.szInfoTitle, title, _TRUNCATE);
    wcsncpy_s(n.szInfo, message, _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &n);
}

void setMode(HWND hwnd, Mode next) {
    if (!SetThreadExecutionState(powerFlags(next))) {
        showError(hwnd, L"Windows 未接受电源请求，模式未切换。");
        return;
    }
    mode = next;
    updateTray(hwnd, false);
}

void toggleVirtual(HWND hwnd, bool enable) {
    if (!enable && !virtualOwned) return;
    const auto r = enable ? virtual_display::Enable() : virtual_display::Disable();
    if (!r.ok) {
        showError(hwnd, r.detail.c_str());
        return;
    }
    virtualOwned = r.active;
    updateTray(hwnd, false);
}

void command(HWND hwnd, UINT id) {
    switch (id) {
    case normal: setMode(hwnd, Mode::normal); break;
    case screenOn: setMode(hwnd, Mode::screenOn); break;
    case displayOff: setMode(hwnd, Mode::allowDisplayOff); break;
    case virtualOn: toggleVirtual(hwnd, true); break;
    case virtualOff: toggleVirtual(hwnd, false); break;
    case quit: SendMessageW(hwnd, WM_CLOSE, 0, 0); break;
    }
}

void menu(HWND hwnd) {
    HMENU m = CreatePopupMenu();
    if (!m) return;
    AppendMenuW(m, MF_STRING | MF_GRAYED, 0, title);
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, normal, modeLabel(Mode::normal));
    AppendMenuW(m, MF_STRING, screenOn, modeLabel(Mode::screenOn));
    AppendMenuW(m, MF_STRING, displayOff, modeLabel(Mode::allowDisplayOff));
    const auto checked = mode == Mode::screenOn ? screenOn : mode == Mode::allowDisplayOff ? displayOff : normal;
    CheckMenuRadioItem(m, normal, displayOff, checked, MF_BYCOMMAND);
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    const auto vr = virtual_display::Query();
    AppendMenuW(m, MF_STRING | ((virtualOwned || !vr.ok) ? MF_GRAYED : 0), virtualOn, L"创建虚拟屏");
    AppendMenuW(m, MF_STRING | (virtualOwned ? 0 : MF_GRAYED), virtualOff, L"移除此程序创建的虚拟屏");
    if (!vr.ok) AppendMenuW(m, MF_STRING | MF_GRAYED, 0, vr.detail.c_str());
    AppendMenuW(m, MF_STRING | MF_GRAYED, 0, hotkeyRegistered ? L"Ctrl+Alt+F10：切换常亮" : L"热键不可用，请使用菜单");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, quit, L"退出");
    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    const UINT selected = static_cast<UINT>(TrackPopupMenu(m, TPM_BOTTOMALIGN | TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY, pt.x, pt.y, 0, hwnd, nullptr));
    PostMessageW(hwnd, WM_NULL, 0, 0);
    DestroyMenu(m);
    if (selected) command(hwnd, selected);
}

LRESULT CALLBACK windowProc(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
    if (taskbarCreated && message == taskbarCreated) {
        updateTray(hwnd, true);
        return 0;
    }
    switch (message) {
    case trayMessage:
        if (w == trayId && l == WM_RBUTTONUP) menu(hwnd);
        if (w == trayId && l == WM_LBUTTONDBLCLK)
            setMode(hwnd, mode == Mode::screenOn ? Mode::normal : Mode::screenOn);
        return 0;
    case startupVirtualMessage:
        toggleVirtual(hwnd, true);
        return 0;
    case WM_HOTKEY:
        if (w == hotkeyId) setMode(hwnd, mode == Mode::screenOn ? Mode::normal : Mode::screenOn);
        return 0;
    case WM_CLOSE:
        if (virtualOwned) {
            toggleVirtual(hwnd, false);
            if (virtualOwned) return 0;
        }
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY: {
        if (hotkeyRegistered) UnregisterHotKey(hwnd, hotkeyId);
        auto n = trayData(hwnd);
        Shell_NotifyIconW(NIM_DELETE, &n);
        SetThreadExecutionState(ES_CONTINUOUS);
        PostQuitMessage(0);
        return 0;
    }
    default: return DefWindowProcW(hwnd, message, w, l);
    }
}
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    const wchar_t* args = GetCommandLineW();
    int argc = 0;
    auto argv = CommandLineToArgvW(args, &argc);
    if (!argv) return 2;
    const bool selfTest = argc == 2 && wcscmp(argv[1], L"--self-test") == 0;
    const bool check = argc == 2 && wcscmp(argv[1], L"--check") == 0;
    const bool startVirtual = argc == 2 && wcscmp(argv[1], L"--virtual-on-start") == 0;
    LocalFree(argv);
    if (selfTest) {
        if (powerFlags(Mode::normal) != ES_CONTINUOUS ||
            powerFlags(Mode::screenOn) != (ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED) ||
            powerFlags(Mode::allowDisplayOff) != (ES_CONTINUOUS | ES_SYSTEM_REQUIRED) ||
            hotkeyCode == VK_F11) return 3;
        return 0;
    }
    if (check) return virtual_display::Query().ok ? 0 : 4;
    if (argc != 1 && !startVirtual) return 2;
    HANDLE guard = CreateMutexW(nullptr, FALSE, mutexName);
    if (!guard) return 2;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(guard);
        return 0;
    }
    taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    WNDCLASSW klass{};
    klass.lpfnWndProc = windowProc;
    klass.hInstance = instance;
    klass.lpszClassName = windowClass;
    if (!RegisterClassW(&klass)) {
        CloseHandle(guard);
        return 2;
    }
    HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, windowClass, title, WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
    if (!hwnd) {
        CloseHandle(guard);
        return 2;
    }
    hotkeyRegistered = RegisterHotKey(hwnd, hotkeyId, hotkeyModifiers, hotkeyCode) != FALSE;
    const auto initialVirtual = virtual_display::Query();
    virtualOwned = initialVirtual.ok && initialVirtual.active;
    updateTray(hwnd, true);
    if (startVirtual && !virtualOwned) PostMessageW(hwnd, startupVirtualMessage, 0, 0);
    MSG msg{};
    int state;
    while ((state = GetMessageW(&msg, nullptr, 0, 0)) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (state < 0) DestroyWindow(hwnd);
    CloseHandle(guard);
    return state < 0 ? 2 : 0;
}

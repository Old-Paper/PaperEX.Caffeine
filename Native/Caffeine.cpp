#include <windows.h>
#include <shellapi.h>
#include <cwchar>
#include <string>
#include "VirtualDisplay.h"
#include "DisplayGuard.h"

namespace {
constexpr UINT trayMessage = WM_APP + 1;
constexpr UINT trayId = 1;
constexpr UINT_PTR recoveryTimer = 8;
constexpr auto title = L"PaperEX.Caffeine";
constexpr auto windowClass = L"PaperEX.Caffeine.2.Tray";
constexpr auto mutexName = L"Local\\PaperEX.Caffeine.SingleInstance";
enum class Mode { normal, screenOn, allowDisplayOff };
enum Command : UINT { normal = 100, screenOn, displayOff, virtualSwitch, customizeKey, quit };
Mode mode = Mode::normal;
UINT taskbarCreated{};
bool virtualOwned{};
struct Key { UINT mods, vk; };
constexpr Key initial{MOD_CONTROL | MOD_ALT | MOD_SHIFT, VK_F9};
constexpr int dlgId=101, keys=1101, ctrl=1102, alt=1103, shift=1104, reset=1105, note=1106;
Key binding=initial;
int bindingId=4509;
bool bound{}, editing{};
constexpr bool Valid(Key k) {
    return (k.mods==3 || k.mods==5 || k.mods==6 || k.mods==7) &&
        ((k.vk>=VK_F1 && k.vk<=VK_F11) || (k.vk>='A' && k.vk<='Z') || (k.vk>='0' && k.vk<='9')) &&
        !(k.mods==(MOD_CONTROL|MOD_ALT) && k.vk==VK_F11);
}
std::wstring Config() {
    wchar_t root[2048]{};
    const DWORD n=GetEnvironmentVariableW(L"LOCALAPPDATA",root,2048);
    return n && n<2048 ? std::wstring(root)+L"\\PaperEX.Caffeine\\hotkey.ini" : L"";
}
Key ReadKey() {
    const auto f=Config();
    if(f.empty()) return initial;
    const Key k{GetPrivateProfileIntW(L"VirtualDisplay",L"Modifiers",initial.mods,f.c_str()),
                GetPrivateProfileIntW(L"VirtualDisplay",L"Key",initial.vk,f.c_str())};
    return Valid(k)?k:initial;
}
bool SaveKey(Key k) {
    const auto f=Config();
    if(f.empty()) return false;
    const auto parent=f.substr(0,f.rfind(L'\\'));
    if(!CreateDirectoryW(parent.c_str(),nullptr) && GetLastError()!=ERROR_ALREADY_EXISTS) return false;
    const DWORD attr=GetFileAttributesW(parent.c_str());
    if(attr==INVALID_FILE_ATTRIBUTES || !(attr&FILE_ATTRIBUTE_DIRECTORY) || (attr&FILE_ATTRIBUTE_REPARSE_POINT)) return false;
    std::wstring data=L"Modifiers="+std::to_wstring(k.mods);
    data.push_back(L'\0');
    data+=L"Key="+std::to_wstring(k.vk);
    data.push_back(L'\0');
    return WritePrivateProfileSectionW(L"VirtualDisplay",data.c_str(),f.c_str())!=FALSE;
}
std::wstring Name(UINT vk) {
    return vk>=VK_F1 && vk<=VK_F11 ? L"F"+std::to_wstring(vk-VK_F1+1)
                                    : std::wstring(1,static_cast<wchar_t>(vk));
}
std::wstring KeyText() {
    std::wstring v;
    if(binding.mods&MOD_CONTROL) v+=L"Ctrl+";
    if(binding.mods&MOD_ALT) v+=L"Alt+";
    if(binding.mods&MOD_SHIFT) v+=L"Shift+";
    return v+Name(binding.vk);
}
bool Bind(HWND owner, Key k, bool save) {
    if(!Valid(k)) return false;
    if(bound && binding.mods==k.mods && binding.vk==k.vk) return !save || SaveKey(k);
    const int id=bound && bindingId==4509?4511:4509;
    if(!RegisterHotKey(owner,id,k.mods|MOD_NOREPEAT,k.vk)) return false;
    if(save && !SaveKey(k)) { UnregisterHotKey(owner,id); return false; }
    if(bound) UnregisterHotKey(owner,bindingId);
    binding=k; bindingId=id; bound=true; return true;
}
void Fill(HWND d, Key k) {
    CheckDlgButton(d,ctrl,k.mods&MOD_CONTROL?BST_CHECKED:BST_UNCHECKED);
    CheckDlgButton(d,alt,k.mods&MOD_ALT?BST_CHECKED:BST_UNCHECKED);
    CheckDlgButton(d,shift,k.mods&MOD_SHIFT?BST_CHECKED:BST_UNCHECKED);
    const auto n=SendDlgItemMessageW(d,keys,CB_GETCOUNT,0,0);
    for(LRESULT i=0;i<n;++i) {
        if(SendDlgItemMessageW(d,keys,CB_GETITEMDATA,static_cast<WPARAM>(i),0)!=k.vk) continue;
        SendDlgItemMessageW(d,keys,CB_SETCURSEL,static_cast<WPARAM>(i),0); break;
    }
}
INT_PTR CALLBACK EditDialog(HWND d, UINT m, WPARAM w, LPARAM l) {
    if(m==WM_INITDIALOG) {
        SetWindowLongPtrW(d,DWLP_USER,l);
        SetWindowTextW(d,L"自定义虚拟屏快捷键");
        SetDlgItemTextW(d,note,L"选择至少两个修饰键和一个主键。");
        SetDlgItemTextW(d,reset,L"恢复默认");
        SetDlgItemTextW(d,IDOK,L"保存");
        SetDlgItemTextW(d,IDCANCEL,L"取消");
        for(UINT k=0;k<256;++k) if(Valid({initial.mods,k})) {
            const auto item=Name(k);
            const auto i=SendDlgItemMessageW(d,keys,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(item.c_str()));
            if(i>=0) SendDlgItemMessageW(d,keys,CB_SETITEMDATA,static_cast<WPARAM>(i),k);
        }
        Fill(d,binding); return TRUE;
    }
    if(m!=WM_COMMAND) return FALSE;
    switch(LOWORD(w)) {
    case reset: Fill(d,initial); return TRUE;
    case IDCANCEL: EndDialog(d,IDCANCEL); return TRUE;
    case IDOK: {
        const auto row=SendDlgItemMessageW(d,keys,CB_GETCURSEL,0,0);
        const Key k{(IsDlgButtonChecked(d,ctrl)==BST_CHECKED?MOD_CONTROL:0u) |
                    (IsDlgButtonChecked(d,alt)==BST_CHECKED?MOD_ALT:0u) |
                    (IsDlgButtonChecked(d,shift)==BST_CHECKED?MOD_SHIFT:0u),
                    row<0?0u:static_cast<UINT>(SendDlgItemMessageW(d,keys,CB_GETITEMDATA,static_cast<WPARAM>(row),0))};
        if(!Valid(k)) { SetDlgItemTextW(d,note,L"组合无效；Ctrl+Alt+F11 保留给旧版。"); return TRUE; }
        if(!Bind(reinterpret_cast<HWND>(GetWindowLongPtrW(d,DWLP_USER)),k,true)) {
            SetDlgItemTextW(d,note,L"组合被占用或无法保存；原设置未动。"); return TRUE;
        }
        EndDialog(d,IDOK); return TRUE;
    }
    default: return FALSE;
    }
}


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
    if (!SetThreadExecutionState(powerFlags(next) | (virtualOwned ? ES_SYSTEM_REQUIRED : 0u))) {
        showError(hwnd, L"Windows 未接受电源请求，模式未切换。");
        return;
    }
    mode = next;
    updateTray(hwnd, false);
}

void toggleVirtual(HWND hwnd, bool enable) {
    if (!enable && !virtualOwned) return;
    // Keep the operating system awake before moving the desktop away from physical screens.
    if (enable && !virtualOwned && !SetThreadExecutionState(powerFlags(mode) | ES_SYSTEM_REQUIRED)) {
        showError(hwnd, L"Windows 未接受防休眠请求，实体屏不关闭。");
        return;
    }
    const auto r = enable ? virtual_display::Enable() : virtual_display::Disable();
    virtualOwned = r.active;
    SetThreadExecutionState(powerFlags(mode) | (virtualOwned ? ES_SYSTEM_REQUIRED : 0u));
    if (virtualOwned) SetTimer(hwnd,recoveryTimer,1800,nullptr);
    else KillTimer(hwnd,recoveryTimer);
    updateTray(hwnd,false);
    if (!r.ok) showError(hwnd,r.detail.c_str());
}

void command(HWND hwnd, UINT id) {
    switch (id) {
    case normal: setMode(hwnd, Mode::normal); break;
    case screenOn: setMode(hwnd, Mode::screenOn); break;
    case displayOff: setMode(hwnd, Mode::allowDisplayOff); break;
    case virtualSwitch: toggleVirtual(hwnd, !virtualOwned); break;
    case customizeKey:
        if (!editing) {
            editing = true;
            DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(dlgId),
                            hwnd, EditDialog, reinterpret_cast<LPARAM>(hwnd));
            editing = false;
        }
        break;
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
    AppendMenuW(m, MF_STRING | ((!virtualOwned && !vr.ok) ? MF_GRAYED : 0), virtualSwitch,
                virtualOwned ? L"恢复真实显示器" : L"切到仅虚拟屏（实体屏黑屏）");
    if (!vr.ok) AppendMenuW(m, MF_STRING | MF_GRAYED, 0, vr.detail.c_str());
    const std::wstring keyLabel = L"自定义快捷键（" + KeyText() + (bound ? L"）" : L" 未注册）");
    AppendMenuW(m, MF_STRING, customizeKey, keyLabel.c_str());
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
    case WM_HOTKEY:
        if (!editing && bound && w == static_cast<WPARAM>(bindingId)) toggleVirtual(hwnd, !virtualOwned);
        return 0;
    case WM_TIMER:
        if (w==recoveryTimer && virtualOwned && virtual_display::RecoverIfLost()) {
            virtualOwned=false;
            KillTimer(hwnd,recoveryTimer);
            SetThreadExecutionState(powerFlags(mode));
            updateTray(hwnd,false);
            showError(hwnd,L"虚拟屏失联，已恢复实体显示。");
        }
        return 0;
    case WM_QUERYENDSESSION:
        if (virtualOwned) toggleVirtual(hwnd,false);
        return TRUE;
    case WM_CLOSE:
        if (virtualOwned) {
            toggleVirtual(hwnd, false);
            if (virtualOwned) return 0;
        }
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY: {
        if (bound) UnregisterHotKey(hwnd, bindingId);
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
    int guardStatus=0;
    if (display_guard::HandleCommand(argc,argv,guardStatus)) {
        LocalFree(argv);
        return guardStatus;
    }
    const bool selfTest = argc == 2 && wcscmp(argv[1], L"--self-test") == 0;
    const bool check = argc == 2 && wcscmp(argv[1], L"--check") == 0;
    const bool probeGuard = argc == 2 && wcscmp(argv[1], L"--probe-guard") == 0;
    const bool probeHotkey = argc == 2 && wcscmp(argv[1], L"--probe-virtual-hotkey") == 0;
    LocalFree(argv);
    if (selfTest) {
        if (powerFlags(Mode::normal) != ES_CONTINUOUS ||
            powerFlags(Mode::screenOn) != (ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED) ||
            powerFlags(Mode::allowDisplayOff) != (ES_CONTINUOUS | ES_SYSTEM_REQUIRED) ||
            !Valid(initial) || Valid({MOD_CONTROL | MOD_ALT, VK_F11}) ||
            Valid({MOD_CONTROL, VK_F9}) ||
            !FindResourceW(instance, MAKEINTRESOURCEW(dlgId), RT_DIALOG)) return 3;
        return 0;
    }
    if (check) return virtual_display::Query().ok ? 0 : 4;
    if (probeGuard) return virtual_display::ProbeGuard() ? 0 : 7;
    if (probeHotkey) {
        if (!RegisterHotKey(nullptr, 4509, initial.mods | MOD_NOREPEAT, initial.vk)) return 5;
        return UnregisterHotKey(nullptr, 4509) ? 0 : 6;
    }
    if (argc != 1) return 2;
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
    binding = ReadKey();
    Bind(hwnd, binding, false);
    const auto initialVirtual = virtual_display::Query();
    virtualOwned = initialVirtual.ok && initialVirtual.active;
    updateTray(hwnd, true);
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

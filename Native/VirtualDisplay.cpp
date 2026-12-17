#include <windows.h>
#include <swdevice.h>
#include <setupapi.h>
#include <initguid.h>
#include <devguid.h>
#include <algorithm>
#include <array>
#include <cwchar>
#include <string>
#include <vector>
#include "VirtualDisplay.h"

namespace {
constexpr wchar_t kEnumerator[] = L"PaperEX.Caffeine";
constexpr wchar_t kInstance[] = L"VirtualScreen";
constexpr wchar_t kHardware[] = L"MttVDD\0";
constexpr wchar_t kNoDriver[] = L"未检测到已暂存的 MttVDD x64 签名驱动；没有创建屏幕。";
HSWDEVICE device = nullptr;
std::wstring ownedId;
struct Completion { HANDLE event; HRESULT result{E_FAIL}; std::wstring id; };
void CALLBACK Created(HSWDEVICE, HRESULT hr, PVOID context, PCWSTR id) {
    auto* done = static_cast<Completion*>(context);
    done->result = hr;
    try { if (id) done->id = id; }
    catch (...) { done->result = E_OUTOFMEMORY; }
    SetEvent(done->event);
}
std::wstring ErrorCode(HRESULT hr) {
    wchar_t out[32]{};
    swprintf_s(out, L"0x%08lX", static_cast<unsigned long>(hr));
    return out;
}
bool DriverStaged() {
    wchar_t dir[MAX_PATH]{};
    const UINT n = GetWindowsDirectoryW(dir, MAX_PATH);
    if (!n || n >= MAX_PATH) return false;
    const std::wstring base = std::wstring(dir) + L"\\System32\\DriverStore\\FileRepository\\";
    WIN32_FIND_DATAW file{};
    HANDLE find = FindFirstFileW((base + L"mttvdd.inf_amd64_*").c_str(), &file);
    if (find == INVALID_HANDLE_VALUE) return false;
    bool found = false;
    do {
        if (!(file.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        const std::wstring folder = base + file.cFileName;
        if (GetFileAttributesW((folder + L"\\MttVDD.inf").c_str()) != INVALID_FILE_ATTRIBUTES &&
            GetFileAttributesW((folder + L"\\MttVDD.cat").c_str()) != INVALID_FILE_ATTRIBUTES) {
            found = true; break;
        }
    } while (FindNextFileW(find, &file));
    FindClose(find);
    return found;
}
bool ExistingMttVdd() {
    HDEVINFO set = SetupDiGetClassDevsW(&GUID_DEVCLASS_DISPLAY, nullptr, nullptr, DIGCF_PRESENT);
    if (set == INVALID_HANDLE_VALUE) return true; // fail closed
    bool seen = false;
    SP_DEVINFO_DATA info{};
    info.cbSize = sizeof(info);
    DWORD i = 0;
    for (; SetupDiEnumDeviceInfo(set, i, &info); ++i) {
        wchar_t ids[1024]{};
        DWORD type{};
        if (!SetupDiGetDeviceRegistryPropertyW(set, &info, SPDRP_HARDWAREID, &type,
                reinterpret_cast<PBYTE>(ids), sizeof(ids) - 2 * sizeof(wchar_t), nullptr) ||
                type != REG_MULTI_SZ) continue;
        for (const wchar_t* p = ids; *p; p += wcslen(p) + 1) {
            if (!_wcsicmp(p, L"ROOT\\MttVDD") || !_wcsicmp(p, L"MttVDD")) {
                seen = true; break;
            }
        }
        if (seen) break;
    }
    if (!seen && GetLastError() != ERROR_NO_MORE_ITEMS) seen = true;
    SetupDiDestroyDeviceInfoList(set);
    return seen;
}
std::wstring AdapterInstance(LUID adapter) {
    DISPLAYCONFIG_ADAPTER_NAME name{};
    name.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_ADAPTER_NAME;
    name.header.size = sizeof(name);
    name.header.adapterId = adapter;
    if (DisplayConfigGetDeviceInfo(&name.header) != ERROR_SUCCESS) return {};
    std::wstring path = name.adapterDevicePath;
    if (path.rfind(L"\\\\?\\", 0) != 0) return {};
    const auto suffix = path.rfind(L"#{");
    if (suffix == std::wstring::npos || suffix <= 4) return {};
    path = path.substr(4, suffix - 4);
    std::replace(path.begin(), path.end(), L'#', L'\\');
    return path;
}
struct Screens { bool ok{}; int physical{}; int owned{}; };
Screens ActiveScreens() {
    for (int tryNo = 0; tryNo < 4; ++tryNo) {
        UINT32 paths{}, modes{};
        LONG rc = GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &paths, &modes);
        if (rc != ERROR_SUCCESS) return {};
        std::vector<DISPLAYCONFIG_PATH_INFO> pp(paths ? paths : 1);
        std::vector<DISPLAYCONFIG_MODE_INFO> mm(modes ? modes : 1);
        rc = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &paths, pp.data(), &modes, mm.data(), nullptr);
        if (rc == ERROR_INSUFFICIENT_BUFFER) continue;
        if (rc != ERROR_SUCCESS) return {};
        Screens out{true};
        for (UINT32 i = 0; i < paths; ++i) {
            const auto& target = pp[i].targetInfo;
            if (!target.targetAvailable) continue;
            const auto instance = AdapterInstance(target.adapterId);
            if (!ownedId.empty() && !instance.empty() && !_wcsicmp(instance.c_str(), ownedId.c_str())) {
                ++out.owned;
                continue;
            }
            switch (target.outputTechnology) {
            case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_HD15:
            case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DVI:
            case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_HDMI:
            case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_LVDS:
            case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EXTERNAL:
            case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EMBEDDED:
            case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_UDI_EXTERNAL:
            case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_UDI_EMBEDDED:
            case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INTERNAL:
                if (!instance.empty() && (instance.rfind(L"PCI\\", 0) == 0 ||
                                         instance.rfind(L"pci\\", 0) == 0)) ++out.physical;
                break;
            default: break;
            }
        }
        return out;
    }
    return {};
}
void CloseOwned() {
    if (device) SwDeviceClose(device);
    device = nullptr;
    ownedId.clear();
}
}

namespace virtual_display {
Result Query() {
    const auto screens = ActiveScreens();
    if (device) {
        if (!screens.ok) return {false, false, L"无法核对显示拓扑；没有改动。"};
        if (screens.owned) return {true, true, L"本进程的虚拟屏已上线；不会关闭实体屏。"};
        return {false, false, L"本进程的虚拟显示设备已创建，但 Windows 尚未激活屏幕。"};
    }
    if (!DriverStaged()) return {false, false, kNoDriver};
    if (ExistingMttVdd()) return {false, false, L"已有其他 MttVDD 实例，保留原状，不接管。"};
    if (!screens.ok || !screens.physical) return {false, false, L"需要先有一块可确认的物理显示屏。"};
    return {true, false, L"签名驱动已暂存，可以新增一块虚拟屏。"};
}
Result Enable() {
    if (device) return Query();
    const auto state = Query();
    if (!state.ok) return state;
    Completion done{};
    done.event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!done.event) return {false, false, L"无法建立虚拟设备等待事件。"};
    SW_DEVICE_CREATE_INFO info{};
    info.cbSize = sizeof(info);
    info.pszInstanceId = kInstance;
    info.pszzHardwareIds = kHardware;
    info.pszDeviceDescription = L"PaperEX.Caffeine Virtual Screen";
    info.CapabilityFlags = SWDeviceCapabilitiesRemovable | SWDeviceCapabilitiesDriverRequired |
                           SWDeviceCapabilitiesSilentInstall;
    HRESULT hr = SwDeviceCreate(kEnumerator, L"HTREE\\ROOT\\0", &info, 0, nullptr, Created, &done, &device);
    if (SUCCEEDED(hr)) {
        if (WaitForSingleObject(done.event, 6500) == WAIT_OBJECT_0) hr = done.result;
        else hr = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
    }
    if (FAILED(hr) || done.id.empty()) {
        CloseOwned(); // also drains callback before Completion is destroyed
        CloseHandle(done.event);
        return {false, false, L"未创建虚拟设备：" + ErrorCode(FAILED(hr) ? hr : E_FAIL) +
             L"。请检查驱动或 Windows 管理员权限；没有切换屏幕。"};
    }
    CloseHandle(done.event);
    ownedId = std::move(done.id);
    for (int i = 0; i < 22; ++i) {
        const auto now = ActiveScreens();
        if (now.ok && now.owned == 1 && now.physical) {
            return {true, true, L"已创建一块虚拟屏，实体屏仍在使用。"};
        }
        if (now.ok && now.owned > 1) break;
        Sleep(250);
    }
    CloseOwned();
    return {false, false, L"未能同时核实一块虚拟屏和保留的实体屏；已释放本次创建的设备。"};
}
Result Disable() {
    if (!device) return {true, false, L"没有本程序创建的虚拟屏；未动其他屏幕。"};
    const auto screens = ActiveScreens();
    if (!screens.ok || !screens.physical)
        return {false, screens.owned != 0, L"未确认实体屏在线，暂不关闭虚拟屏；请先在 Windows 显示设置中启用实体屏。"};
    CloseOwned();
    return {true, false, L"已释放本程序创建的虚拟屏；未操作其他显示器。"};
}
}

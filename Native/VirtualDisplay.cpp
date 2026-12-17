#include <windows.h>
#include <swdevice.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <initguid.h>
#include <devguid.h>
#include <algorithm>
#include <array>
#include <cwchar>
#include <string>
#include <vector>
#include "VirtualDisplay.h"
#include "DisplayGuard.h"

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
std::wstring InterfaceToInstance(std::wstring path) {
    if (path.rfind(L"\\\\?\\", 0) != 0) return {};
    const auto suffix = path.rfind(L"#{");
    if (suffix == std::wstring::npos || suffix <= 4) return {};
    path = path.substr(4, suffix - 4);
    std::replace(path.begin(), path.end(), L'#', L'\\');
    return path;
}
std::wstring AdapterInstance(LUID adapter) {
    DISPLAYCONFIG_ADAPTER_NAME name{};
    name.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_ADAPTER_NAME;
    name.header.size = sizeof(name);
    name.header.adapterId = adapter;
    if (DisplayConfigGetDeviceInfo(&name.header) != ERROR_SUCCESS) return {};
    return InterfaceToInstance(name.adapterDevicePath);
}
bool OwnedTarget(const DISPLAYCONFIG_PATH_TARGET_INFO& target) {
    if (ownedId.empty() || !target.targetAvailable) return false;
    DISPLAYCONFIG_TARGET_DEVICE_NAME info{};
    info.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
    info.header.size = sizeof(info);
    info.header.adapterId = target.adapterId;
    info.header.id = target.id;
    if (DisplayConfigGetDeviceInfo(&info.header) == ERROR_SUCCESS) {
        auto instance = InterfaceToInstance(info.monitorDevicePath);
        DEVINST node{};
        if (!instance.empty() &&
            CM_Locate_DevNodeW(&node, instance.data(), CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS) {
            for (unsigned level = 0; level < 8; ++level) {
                wchar_t name[MAX_DEVICE_ID_LEN]{};
                if (CM_Get_Device_IDW(node, name, MAX_DEVICE_ID_LEN, 0) == CR_SUCCESS &&
                    !_wcsicmp(name, ownedId.c_str())) return true;
                DEVINST parent{};
                if (CM_Get_Parent(&parent, node, 0) != CR_SUCCESS) break;
                node = parent;
            }
        }
    }
    // Some graphics stacks do return the software device as the adapter.
    const auto adapter = AdapterInstance(target.adapterId);
    return !adapter.empty() && !_wcsicmp(adapter.c_str(), ownedId.c_str());
}
struct Paths {
    bool ok{};
    std::vector<DISPLAYCONFIG_PATH_INFO> paths;
    std::vector<DISPLAYCONFIG_MODE_INFO> modes;
};
Paths ReadPaths(UINT32 query) {
    for (int tryNo = 0; tryNo < 4; ++tryNo) {
        UINT32 paths{}, modes{};
        LONG rc = GetDisplayConfigBufferSizes(query, &paths, &modes);
        if (rc != ERROR_SUCCESS) return {};
        Paths result{};
        result.paths.resize(paths ? paths : 1);
        result.modes.resize(modes ? modes : 1);
        rc = QueryDisplayConfig(query, &paths, result.paths.data(), &modes, result.modes.data(), nullptr);
        if (rc == ERROR_INSUFFICIENT_BUFFER) continue;
        if (rc != ERROR_SUCCESS) return {};
        result.ok = true;
        result.paths.resize(paths);
        result.modes.resize(modes);
        return result;
    }
    return {};
}
struct Screens { bool ok{}; int physical{}; int owned{}; };
Screens CountScreens(const Paths& in) {
    if (!in.ok) return {};
    Screens out{true};
    for (const auto& p : in.paths) {
        const auto& target = p.targetInfo;
        if (!target.targetAvailable) continue;
        if (OwnedTarget(target)) {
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
        case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INTERNAL: {
            const auto adapter = AdapterInstance(target.adapterId);
            if (!_wcsnicmp(adapter.c_str(), L"PCI\\", 4)) ++out.physical;
            break;
        }
        default: break;
        }
    }
    return out;
}
Screens ActiveScreens() { return CountScreens(ReadPaths(QDC_ONLY_ACTIVE_PATHS)); }
bool SameEndpoint(LUID a, UINT32 aId, LUID b, UINT32 bId) {
    return a.HighPart == b.HighPart && a.LowPart == b.LowPart && aId == bId;
}
LONG ApplyPaths(Paths data, UINT32 action) {
    return SetDisplayConfig(static_cast<UINT32>(data.paths.size()), data.paths.data(),
        static_cast<UINT32>(data.modes.size()), data.modes.data(), action | SDC_USE_SUPPLIED_DISPLAY_CONFIG);
}
bool StillContains(const Paths& expected, const Paths& current) {
    return current.ok && std::all_of(expected.paths.begin(), expected.paths.end(),
        [&](const DISPLAYCONFIG_PATH_INFO& was) {
            return std::any_of(current.paths.begin(), current.paths.end(), [&](const DISPLAYCONFIG_PATH_INFO& is) {
                return SameEndpoint(was.targetInfo.adapterId, was.targetInfo.id,
                                    is.targetInfo.adapterId, is.targetInfo.id) &&
                       SameEndpoint(was.sourceInfo.adapterId, was.sourceInfo.id,
                                    is.sourceInfo.adapterId, is.sourceInfo.id);
            });
        });
}
struct ExtendResult { bool allowed{}; bool active{}; LONG code{}; };
ExtendResult TryExtendOwned() {
    const auto original = ReadPaths(QDC_ONLY_ACTIVE_PATHS);
    const auto screens = CountScreens(original);
    if (!screens.ok || !screens.physical || screens.owned) return {};
    const auto all = ReadPaths(QDC_ALL_PATHS);
    if (!all.ok) return {};
    Paths desired = original;
    for (auto candidate : all.paths) {
        if (!OwnedTarget(candidate.targetInfo)) continue;
        if (std::any_of(original.paths.begin(), original.paths.end(), [&](const DISPLAYCONFIG_PATH_INFO& p) {
            return SameEndpoint(p.sourceInfo.adapterId, p.sourceInfo.id, candidate.sourceInfo.adapterId, candidate.sourceInfo.id);
        })) continue; // never duplicate or replace an existing output source
        candidate.flags |= DISPLAYCONFIG_PATH_ACTIVE;
        candidate.sourceInfo.modeInfoIdx = DISPLAYCONFIG_PATH_MODE_IDX_INVALID;
        candidate.targetInfo.modeInfoIdx = DISPLAYCONFIG_PATH_MODE_IDX_INVALID;
        desired.paths.push_back(candidate);
        // No save-to-database, global topology preset, or allowing changes to existing modes.
        LONG code = ApplyPaths(desired, SDC_VALIDATE);
        if (code != ERROR_SUCCESS) { desired.paths.pop_back(); continue; }
        const auto check = ReadPaths(QDC_ONLY_ACTIVE_PATHS);
        if (check.paths.size() != original.paths.size() || !StillContains(original, check))
            return {true, false, ERROR_RETRY};
        code = ApplyPaths(desired, SDC_APPLY);
        if (code != ERROR_SUCCESS) return {true, false, code};
        for (int i = 0; i < 10; ++i) {
            const auto activated = ReadPaths(QDC_ONLY_ACTIVE_PATHS);
            if (StillContains(original, activated) && CountScreens(activated).owned == 1)
                return {true, true, ERROR_SUCCESS};
            Sleep(200);
        }
        if (ApplyPaths(original, SDC_VALIDATE) == ERROR_SUCCESS)
            ApplyPaths(original, SDC_APPLY);
        return {true, false, ERROR_NOT_READY};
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
        if (screens.owned) return {true, true, L"本进程的虚拟屏已上线。"};
        return {false, false, L"本进程的虚拟显示设备已创建，但 Windows 尚未激活屏幕。"};
    }
    if (!DriverStaged()) return {false, false, kNoDriver};
    if (ExistingMttVdd()) return {false, false, L"已有其他 MttVDD 实例，保留原状，不接管。"};
    if (!screens.ok || !screens.physical) return {false, false, L"需要先有一块可确认的物理显示屏。"};
    return {true, false, L"签名驱动已暂存，可以新增一块虚拟屏。"};
}
static Result EnableExtended() {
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
    for (int i = 0; i < 32; ++i) {
        const auto now = ActiveScreens();
        if (now.ok && now.owned == 1 && now.physical)
            return {true, true, L"已创建一块虚拟屏，实体屏仍在使用。"};
        if (now.ok && now.owned > 1) break;
        if (i >= 8 && i % 4 == 0 && now.ok && now.physical && !now.owned) {
            const auto extend = TryExtendOwned();
            if (extend.active) return {true, true, L"已扩展到本程序新建的虚拟屏，原显示输出未关闭。"};
            if (extend.allowed) {
                CloseOwned();
                return {false, false, L"已识别虚拟屏，但 Windows 未接受安全扩展（" +
                    ErrorCode(HRESULT_FROM_WIN32(extend.code)) + L"）；已释放本次设备。"};
            }
        }
        Sleep(250);
    }
    CloseOwned();
    return {false, false, L"虚拟设备已创建，但 Windows 未报告可用的屏幕路径；已释放设备。现用显示器不变。"};
}
}

namespace {
Paths beforeVirtualOnly;
bool onlyVirtual{};
bool RestorePhysical() {
    if (beforeVirtualOnly.ok &&
        ApplyPaths(beforeVirtualOnly, SDC_VALIDATE)==ERROR_SUCCESS &&
        ApplyPaths(beforeVirtualOnly, SDC_APPLY)==ERROR_SUCCESS) {
        for (int attempt=0; attempt<12; ++attempt) {
            const auto now=ReadPaths(QDC_ONLY_ACTIVE_PATHS);
            if (StillContains(beforeVirtualOnly,now) && CountScreens(now).physical>0) return true;
            Sleep(150);
        }
    }
    // A hot unplug can invalidate the snapshot. Preserve any real output already showing.
    const auto current=ActiveScreens();
    if (current.ok && current.physical>0) return true;
    if (SetDisplayConfig(0,nullptr,0,nullptr,SDC_APPLY | SDC_USE_DATABASE_CURRENT)==ERROR_SUCCESS &&
        ActiveScreens().physical>0) return true;
    if (SetDisplayConfig(0,nullptr,0,nullptr,SDC_VALIDATE | SDC_TOPOLOGY_INTERNAL)==ERROR_SUCCESS &&
        SetDisplayConfig(0,nullptr,0,nullptr,SDC_APPLY | SDC_TOPOLOGY_INTERNAL)==ERROR_SUCCESS &&
        ActiveScreens().physical>0) return true;
    return false;
}

Paths IsolateOwned(const Paths& current) {
    Paths next{};
    for (auto p : current.paths) {
        if (!OwnedTarget(p.targetInfo)) continue;
        if (!next.paths.empty()) return {};
        const auto source=p.sourceInfo.modeInfoIdx;
        const auto target=p.targetInfo.modeInfoIdx;
        p.sourceInfo.modeInfoIdx=DISPLAYCONFIG_PATH_MODE_IDX_INVALID;
        p.targetInfo.modeInfoIdx=DISPLAYCONFIG_PATH_MODE_IDX_INVALID;
        if (source<current.modes.size() && current.modes[source].infoType==DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE) {
            auto mode=current.modes[source];
            mode.sourceMode.position={0,0};
            p.sourceInfo.modeInfoIdx=static_cast<UINT32>(next.modes.size());
            next.modes.push_back(mode);
        }
        if (target<current.modes.size() && current.modes[target].infoType==DISPLAYCONFIG_MODE_INFO_TYPE_TARGET) {
            p.targetInfo.modeInfoIdx=static_cast<UINT32>(next.modes.size());
            next.modes.push_back(current.modes[target]);
        }
        next.paths.push_back(p);
    }
    next.ok=next.paths.size()==1;
    return next;
}
}

namespace virtual_display {
Result Enable() {
    if (device) return Query();
    const auto baseline=ReadPaths(QDC_ONLY_ACTIVE_PATHS);
    const auto baseScreens=CountScreens(baseline);
    if (!baseScreens.ok || !baseScreens.physical ||
        static_cast<size_t>(baseScreens.physical)!=baseline.paths.size())
        return {false,false,L"没有完全确认现有显示输出是实体屏，不关闭任何屏幕。"};
    const auto added=EnableExtended();
    if (!added.ok) return added;
    const auto enlarged=ReadPaths(QDC_ONLY_ACTIVE_PATHS);
    const auto current=CountScreens(enlarged);
    const auto desired=IsolateOwned(enlarged);
    if (!desired.ok || !current.ok || current.owned!=1 || !StillContains(baseline,enlarged) ||
        enlarged.paths.size()!=baseline.paths.size()+1 ||
        ApplyPaths(baseline,SDC_VALIDATE)!=ERROR_SUCCESS ||
        ApplyPaths(desired,SDC_VALIDATE)!=ERROR_SUCCESS ||
        !display_guard::Arm(baseline.paths,baseline.modes)) {
        CloseOwned();
        return {false,false,L"仅虚拟屏或恢复方案未通过检查，已保留实体屏。"};
    }
    beforeVirtualOnly=baseline;
    onlyVirtual=true;
    const auto last=ReadPaths(QDC_ONLY_ACTIVE_PATHS);
    if (last.paths.size()==enlarged.paths.size() && StillContains(enlarged,last) &&
        ApplyPaths(desired,SDC_APPLY)==ERROR_SUCCESS) {
        for (int i=0;i<14;++i) {
            const auto result=ReadPaths(QDC_ONLY_ACTIVE_PATHS);
            const auto state=CountScreens(result);
            if (state.ok && state.owned==1 && result.paths.size()==1)
                return {true,true,L"仅虚拟屏，实体屏停止输出。再按相同快捷键恢复。"};
            Sleep(150);
        }
    }
    if (RestorePhysical()) {
        display_guard::Retire();
        onlyVirtual=false;
        CloseOwned();
        return {false,false,L"没有验证到仅虚拟屏，已恢复实体屏。"};
    }
    // Keep the virtual screen alive so the user retains an available desktop.
    return {false,true,L"未确认实体屏已恢复；保留虚拟屏，再按快捷键重试恢复。"};
}
Result Disable() {
    if (!device) return {true,false,L"没有本程序创建的虚拟屏；未动其他屏幕。"};
    if (onlyVirtual) {
        if (!RestorePhysical())
            return {false,true,L"实体屏还没恢复，保留虚拟屏。请再次尝试关闭虚拟屏，或用 Win+P 恢复。"};
        onlyVirtual=false;
        display_guard::Retire();
    }
    const auto screens=ActiveScreens();
    if (!screens.ok || !screens.physical)
        return {false,true,L"未确认实体屏在线，暂不移除虚拟屏。"};
    CloseOwned();
    beforeVirtualOnly={};
    return {true,false,L"已回到原来的实体显示布局，并移除本程序的虚拟屏。"};
}
bool RecoverIfLost() {
    if (!onlyVirtual) return false;
    const auto current=ActiveScreens();
    if (current.ok && !current.owned) return Disable().ok;
    return false;
}
bool ProbeGuard() {
    const auto current=ReadPaths(QDC_ONLY_ACTIVE_PATHS);
    if (!current.ok || current.paths.empty() || current.modes.empty()) return false;
    // No SetDisplayConfig call: verify the helper handshake and retire it.
    if (!display_guard::Arm(current.paths,current.modes)) return false;
    display_guard::Retire();
    return true;
}
}

#pragma once

#include <windows.h>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <limits>
#include <string>
#include <vector>

namespace display_guard {
namespace detail {

constexpr wchar_t flag[] = L"--internal-display-guard";
constexpr std::uint32_t magic = 0x50455844;
constexpr UINT32 maxPaths = 256;
constexpr UINT32 maxModes = 1024;

struct Shared {
    std::uint32_t signature;
    UINT32 paths;
    UINT32 modes;
    DWORD parentPid;
    DISPLAYCONFIG_PATH_INFO path[maxPaths];
    DISPLAYCONFIG_MODE_INFO mode[maxModes];
};

struct Handle {
    HANDLE h{};
    Handle() = default;
    explicit Handle(HANDLE value) : h(value) {}
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { reset(); }
    void reset(HANDLE value = nullptr) {
        if (h) CloseHandle(h);
        h = value;
    }
    HANDLE release() { const HANDLE value = h; h = nullptr; return value; }
    explicit operator bool() const { return h != nullptr; }
};

struct View {
    void* p;
    ~View() { if (p) UnmapViewOfFile(p); }
};
struct Attributes {
    std::vector<unsigned char> data;
    LPPROC_THREAD_ATTRIBUTE_LIST list{};
    ~Attributes() { if (list) DeleteProcThreadAttributeList(list); }
};

inline Handle retireSignal;
inline Handle guardProcess;

inline std::wstring Number(HANDLE h) {
    return std::to_wstring(reinterpret_cast<std::uintptr_t>(h));
}

inline HANDLE ParseHandle(const wchar_t* text) {
    if (!text || !*text) return nullptr;
    for (const wchar_t* p = text; *p; ++p) if (*p < L'0' || *p > L'9') return nullptr;
    errno = 0;
    wchar_t* end = nullptr;
    const auto n = std::wcstoull(text, &end, 10);
    if (!end || *end || errno || n == 0 || n >= (std::numeric_limits<std::uintptr_t>::max)())
        return nullptr;
    return reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(n));
}

inline bool ExportHandle(HANDLE original, HANDLE& out, DWORD access) {
    return DuplicateHandle(GetCurrentProcess(), original, GetCurrentProcess(), &out,
                           access, TRUE, 0) != FALSE;
}

inline int Restore(Shared& snapshot) {
    // The virtual adapter from the failed parent may need a moment to unload.
    // Try the exact snapshot first, without saving it to the Windows database.
    for (int i = 0; i < 8; ++i) {
        if (i) Sleep(500);
        const LONG applied = SetDisplayConfig(snapshot.paths, snapshot.path, snapshot.modes, snapshot.mode,
                                              SDC_APPLY | SDC_USE_SUPPLIED_DISPLAY_CONFIG);
        if (applied == ERROR_SUCCESS) return 0;
    }
    return 8;
}
}

inline bool HandleCommand(int argc, wchar_t** argv, int& status) {
    using namespace detail;
    if (argc < 2 || std::wcscmp(argv[1], flag) != 0) return false;
    status = 5;
    if (argc != 6) return true;
    Handle parent(ParseHandle(argv[2])), retired(ParseHandle(argv[3])),
           ready(ParseHandle(argv[4])), mapping(ParseHandle(argv[5]));
    if (!parent || !retired || !ready || !mapping) return true;
    const auto pid = GetProcessId(parent.h);
    if (!pid || pid == GetCurrentProcessId()) return true;
    View view{MapViewOfFile(mapping.h, FILE_MAP_READ, 0, 0, sizeof(Shared))};
    if (!view.p) return true;
    const auto* state = static_cast<const Shared*>(view.p);
    if (state->signature != magic || state->parentPid != pid ||
        state->paths == 0 || state->paths > maxPaths || state->modes == 0 || state->modes > maxModes)
        return true;
    Shared snapshot = *state;
    if (!SetEvent(ready.h)) return true;
    HANDLE waiting[] = { retired.h, parent.h };
    const DWORD which = WaitForMultipleObjects(2, waiting, FALSE, INFINITE);
    if (which == WAIT_OBJECT_0) status = 0;
    else if (which == WAIT_OBJECT_0 + 1) status = Restore(snapshot);
    return true;
}

inline bool Arm(const std::vector<DISPLAYCONFIG_PATH_INFO>& paths,
                const std::vector<DISPLAYCONFIG_MODE_INFO>& modes) {
    using namespace detail;
    if (retireSignal || guardProcess || paths.empty() || modes.empty() ||
        paths.size() > maxPaths || modes.size() > maxModes)
        return false;

    Handle retired(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    Handle ready(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    Handle map(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                  static_cast<DWORD>(sizeof(Shared)), nullptr));
    if (!retired || !ready || !map) return false;
    View view{MapViewOfFile(map.h, FILE_MAP_WRITE, 0, 0, sizeof(Shared))};
    if (!view.p) return false;
    auto* state = static_cast<Shared*>(view.p);
    state->paths = static_cast<UINT32>(paths.size());
    state->modes = static_cast<UINT32>(modes.size());
    state->parentPid = GetCurrentProcessId();
    std::memcpy(state->path, paths.data(), paths.size() * sizeof(paths[0]));
    std::memcpy(state->mode, modes.data(), modes.size() * sizeof(modes[0]));
    state->signature = magic;

    // Mark only these dedicated clones inheritable; all other app handles
    // (including the software device) are excluded from the child process.
    Handle childParent, childRetired, childReady, childMap;
    if (!ExportHandle(GetCurrentProcess(), childParent.h, SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION) ||
        !ExportHandle(retired.h, childRetired.h, SYNCHRONIZE) ||
        !ExportHandle(ready.h, childReady.h, EVENT_MODIFY_STATE) ||
        !ExportHandle(map.h, childMap.h, SECTION_MAP_READ)) return false;
    HANDLE inherited[] = { childParent.h, childRetired.h, childReady.h, childMap.h };
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    if (!size) return false;
    Attributes attr;
    attr.data.resize(size);
    auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attr.data.data());
    if (!InitializeProcThreadAttributeList(list, 1, 0, &size)) return false;
    attr.list = list;
    if (!UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                   inherited, sizeof(inherited), nullptr, nullptr)) return false;

    std::wstring executable(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
    if (!length || length >= executable.size()) return false;
    executable.resize(length);
    std::wstring command = L"\"" + executable + L"\" " + flag + L" " + Number(childParent.h) +
        L" " + Number(childRetired.h) + L" " + Number(childReady.h) + L" " + Number(childMap.h);
    STARTUPINFOEXW start{};
    start.StartupInfo.cb = sizeof(start);
    start.lpAttributeList = list;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, TRUE,
                        EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW, nullptr, nullptr,
                        &start.StartupInfo, &pi)) return false;
    Handle process(pi.hProcess), thread(pi.hThread);
    HANDLE wait[] = { ready.h, process.h };
    if (WaitForMultipleObjects(2, wait, FALSE, 3000) != WAIT_OBJECT_0 ||
        WaitForSingleObject(process.h, 0) != WAIT_TIMEOUT) {
        SetEvent(retired.h);
        return false;
    }
    retireSignal.reset(retired.release());
    guardProcess.reset(process.release());
    return true;
}

inline void Retire() {
    using namespace detail;
    if (!retireSignal) return;
    SetEvent(retireSignal.h);
    retireSignal.reset();
    guardProcess.reset();
}
}

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <objbase.h>
#include <filesystem>
#include <string>
#include <vector>

namespace {
constexpr wchar_t title[] = L"PaperEX.Caffeine 2.0 安装器";
HINSTANCE self{};
struct Payload { int id; const wchar_t* name; };
constexpr Payload app{101, L"PaperEX.Caffeine.exe"};
constexpr Payload upstreamLicense{105, L"MttVDD-LICENSE.txt"};
constexpr Payload driver[] = {{102,L"MttVDD.inf"},{103,L"MttVDD.cat"},{104,L"MttVDD.dll"},{105,L"MttVDD-LICENSE.txt"}};
struct Bytes { const void* ptr{}; DWORD size{}; };
Bytes Read(int id) {
    const HRSRC res = FindResourceW(self, MAKEINTRESOURCEW(id), RT_RCDATA);
    if (!res) return {};
    const auto mem = LoadResource(self, res);
    return mem ? Bytes{LockResource(mem), SizeofResource(self,res)} : Bytes{};
}
bool Write(const std::filesystem::path& folder, Payload payload) {
    const auto data = Read(payload.id);
    if (!data.ptr || !data.size) return false;
    const auto path = folder / payload.name;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written{};
    const bool ok = WriteFile(h, data.ptr, data.size, &written, nullptr) && written == data.size;
    CloseHandle(h);
    if (!ok) DeleteFileW(path.c_str()); // only a file created by this invocation
    return ok;
}
bool IsAdmin() {
    BYTE sid[SECURITY_MAX_SID_SIZE]{};
    DWORD size = sizeof(sid);
    BOOL member = FALSE;
    return CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, sid, &size) &&
           CheckTokenMembership(nullptr, sid, &member) && member;
}
DWORD WaitFor(HANDLE process) {
    if (!process) return ERROR_INVALID_HANDLE;
    DWORD code = ERROR_GEN_FAILURE;
    if (WaitForSingleObject(process, INFINITE) == WAIT_OBJECT_0) GetExitCodeProcess(process, &code);
    CloseHandle(process);
    return code;
}
DWORD StageDriver() {
    if (!IsAdmin()) return ERROR_ELEVATION_REQUIRED;
    wchar_t tmp[MAX_PATH]{}, guidText[40]{}, system[MAX_PATH]{};
    GUID info{};
    const DWORD count = GetTempPathW(MAX_PATH, tmp);
    const UINT sysCount = GetSystemDirectoryW(system, MAX_PATH);
    if (!count || count >= MAX_PATH || !sysCount || sysCount >= MAX_PATH ||
        FAILED(CoCreateGuid(&info)) || !StringFromGUID2(info, guidText, 40)) return ERROR_INVALID_NAME;
    const auto dir = std::filesystem::path(tmp) / (std::wstring(L"PaperEX-Driver-") + guidText);
    if (!CreateDirectoryW(dir.c_str(), nullptr)) return GetLastError();
    std::vector<std::filesystem::path> created;
    const auto cleanup = [&] {
        for (const auto& f : created) DeleteFileW(f.c_str());
        RemoveDirectoryW(dir.c_str());
    };
    for (auto p : driver) {
        if (!Write(dir, p)) { cleanup(); return ERROR_WRITE_FAULT; }
        created.push_back(dir / p.name);
    }
    const auto bin = std::filesystem::path(system) / L"pnputil.exe";
    std::wstring cmd = L"\"" + bin.wstring() + L"\" /add-driver \"" + (dir / driver[0].name).wstring() + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(bin.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        const DWORD last = GetLastError(); cleanup(); return last;
    }
    CloseHandle(pi.hThread);
    const DWORD code = WaitFor(pi.hProcess);
    cleanup();
    return code;
}
DWORD StartDriverStage() {
    wchar_t path[32768]{};
    const DWORD n = GetModuleFileNameW(self, path, 32768);
    if (!n || n >= 32768) return ERROR_INVALID_NAME;
    SHELLEXECUTEINFOW se{};
    se.cbSize = sizeof(se);
    se.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
    se.lpVerb = L"runas";
    se.lpFile = path;
    se.lpParameters = L"--stage-driver";
    se.nShow = SW_HIDE;
    return ShellExecuteExW(&se) ? WaitFor(se.hProcess) : GetLastError();
}
int Show(const std::wstring& txt, UINT flags) { return MessageBoxW(nullptr, txt.c_str(), title, flags | MB_SETFOREGROUND); }
bool PayloadReady() {
    const auto a = Read(app.id), b = Read(104);
    if (!a.ptr || a.size < 1024 || !b.ptr || b.size < 1024) return false;
    if (*static_cast<const WORD*>(a.ptr) != IMAGE_DOS_SIGNATURE ||
        *static_cast<const WORD*>(b.ptr) != IMAGE_DOS_SIGNATURE) return false;
    for (const auto& p : driver) { const auto d = Read(p.id); if (!d.ptr || !d.size) return false; }
    return true;
}
}

int WINAPI wWinMain(HINSTANCE h, HINSTANCE, PWSTR, int) {
    self = h;
    int argc = 0;
    auto argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return 2;
    const bool verify = argc == 2 && !wcscmp(argv[1], L"--verify-only");
    const bool stage = argc == 2 && !wcscmp(argv[1], L"--stage-driver");
    LocalFree(argv);
    if (!PayloadReady()) return 3;
    if (verify) return 0;
    if (stage) return static_cast<int>(StageDriver());
    if (argc != 1) return 2;
    try {
        PWSTR local{};
        if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr, &local))) return 5;
        const std::filesystem::path dir = std::filesystem::path(local) / L"Programs" / L"PaperEX.Caffeine 2.0";
        CoTaskMemFree(local);
        const auto exe = dir / app.name;
        const DWORD old = GetFileAttributesW(exe.c_str());
        if (old != INVALID_FILE_ATTRIBUTES) {
            Show(L"该目录已经有 2.0，本安装器不会覆盖。若只是要补装驱动，可运行安装器的 --stage-driver 选项（管理员）。\n\n" + exe.wstring(), MB_ICONINFORMATION);
            return 4;
        }
        const int choice = Show(
            L"是否同时安装虚拟屏驱动？\n\n是：安装 2.0，并请求管理员权限，把签名 MttVDD 预置到 Windows 驱动库。\n"
            L"否：只安装 2.0，常亮功能仍可用。\n取消：不做任何更改。\n\n安装不会切屏、启动 2.0、注册开机自启或改动 PanelSwitch。\n\n"
            + dir.wstring(), MB_YESNOCANCEL | MB_ICONQUESTION | MB_DEFBUTTON2);
        if (choice != IDYES && choice != IDNO) return 0;
        std::filesystem::create_directories(dir);
        const auto attrs = GetFileAttributesW(dir.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT) ||
            !Write(dir, app)) {
            Show(L"无法写入新程序文件。未启动驱动安装。", MB_ICONERROR);
            return 5;
        }
        if (!std::filesystem::exists(dir / upstreamLicense.name) && !Write(dir, upstreamLicense)) {
            Show(L"程序已复制，但驱动版权声明未能写入。未启动驱动安装。\n\n" + exe.wstring(), MB_ICONWARNING);
            return 6;
        }
        if (choice == IDNO) {
            Show(L"已安装 2.0（未安装虚拟屏驱动）。程序没有自动启动。\n\n" + exe.wstring(), MB_ICONINFORMATION);
            return 0;
        }
        const auto code = StartDriverStage();
        if (code) {
            Show(L"2.0 已安装；驱动未确认就绪。Windows 返回码：" + std::to_wstring(code)
                + L"。\n\n程序未自动启动。\n\n" + exe.wstring(), MB_ICONWARNING);
            return 7;
        }
        Show(L"2.0 已安装，签名虚拟屏驱动已进入 Windows 驱动库。程序没有自动启动或切屏。\n\n"
            + exe.wstring(), MB_ICONINFORMATION);
        return 0;
    } catch (...) { Show(L"安装遇到文件系统错误，现有程序没有被覆盖。", MB_ICONERROR); return 5; }
}

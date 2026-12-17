#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <objbase.h>
#include <filesystem>
#include <string>
#include <vector>
#include <winver.h>
#include "InstallLinks.h"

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

constexpr int wizardId=201, driverBox=2101, desktopBox=2102, menuBox=2103,
    startupBox=2104, launchBox=2105, targetLabel=2106, introLabel=2107, safetyLabel=2108;
struct Options {
    std::wstring directory;
    bool upgrade{}, driver{}, desktop{true}, menu{true}, startup{}, launch{};
};
INT_PTR CALLBACK Wizard(HWND dlg, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_INITDIALOG) {
        auto* o=reinterpret_cast<Options*>(l);
        SetWindowLongPtrW(dlg,DWLP_USER,l);
        SetWindowTextW(dlg,L"PaperEX.Caffeine 2.0 安装向导");
        SetDlgItemTextW(dlg,introLabel,o->upgrade
            ? L"已检测到旧的咖啡因 2.0。若托盘里已有咖啡因，请先退出它再更新。"
            : L"安装绿色卡带版。请选需要的功能，再点安装。");
        SetDlgItemTextW(dlg,targetLabel,o->directory.c_str());
        SetDlgItemTextW(dlg,driverBox,L"预置签名虚拟屏驱动（需要管理员确认，已装可不选）");
        SetDlgItemTextW(dlg,desktopBox,L"创建桌面快捷方式");
        SetDlgItemTextW(dlg,menuBox,L"创建开始菜单快捷方式");
        SetDlgItemTextW(dlg,startupBox,L"登录 Windows 时启动咖啡因（普通权限，不自动开虚拟屏）");
        SetDlgItemTextW(dlg,launchBox,L"安装完成后以管理员身份启动咖啡因（默认）");
        SetDlgItemTextW(dlg,safetyLabel,L"不会关闭 PanelSwitch、改变电源计划或替你切屏。");
        SetDlgItemTextW(dlg,IDOK,o->upgrade?L"更新":L"安装");
        SetDlgItemTextW(dlg,IDCANCEL,L"取消");
        CheckDlgButton(dlg,desktopBox,BST_CHECKED);
        CheckDlgButton(dlg,menuBox,BST_CHECKED);
        CheckDlgButton(dlg,launchBox,BST_CHECKED);
        return TRUE;
    }
    if (msg!=WM_COMMAND) return FALSE;
    if (LOWORD(w)==IDCANCEL) { EndDialog(dlg,IDCANCEL); return TRUE; }
    if (LOWORD(w)==IDOK) {
        auto* o=reinterpret_cast<Options*>(GetWindowLongPtrW(dlg,DWLP_USER));
        o->driver=IsDlgButtonChecked(dlg,driverBox)==BST_CHECKED;
        o->desktop=IsDlgButtonChecked(dlg,desktopBox)==BST_CHECKED;
        o->menu=IsDlgButtonChecked(dlg,menuBox)==BST_CHECKED;
        o->startup=IsDlgButtonChecked(dlg,startupBox)==BST_CHECKED;
        o->launch=IsDlgButtonChecked(dlg,launchBox)==BST_CHECKED;
        EndDialog(dlg,IDOK);
        return TRUE;
    }
    return FALSE;
}
bool IsProduct(const std::filesystem::path& path) {
    DWORD dummy{};
    const DWORD bytes=GetFileVersionInfoSizeW(path.c_str(),&dummy);
    if (!bytes || bytes > 1024*1024) return false;
    std::vector<BYTE> data(bytes);
    if (!GetFileVersionInfoW(path.c_str(),0,bytes,data.data())) return false;
    void* text=nullptr;
    UINT count{};
    return VerQueryValueW(data.data(),L"\\StringFileInfo\\040904b0\\ProductName",&text,&count) &&
        text && count>0 && !_wcsicmp(static_cast<const wchar_t*>(text),L"PaperEX.Caffeine");
}
bool InstallApp(const std::filesystem::path& dir, bool upgrade) {
    const auto final=dir/app.name;
    if (!upgrade) return Write(dir,app);
    const DWORD tag=GetFileAttributesW(final.c_str());
    if (tag==INVALID_FILE_ATTRIBUTES || (tag&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))
            || !IsProduct(final)) return false;
    // Never try to replace the program while a 2.0 tray is open.
    if (FindWindowW(L"PaperEX.Caffeine.2.Tray",L"PaperEX.Caffeine")) return false;
    GUID guid{};
    wchar_t g[40]{};
    if (FAILED(CoCreateGuid(&guid)) || !StringFromGUID2(guid,g,40)) return false;
    const std::wstring next=std::wstring(L"PaperEX.Caffeine.next-")+g+L".exe";
    const std::wstring backup=std::wstring(L"PaperEX.Caffeine.previous-")+g+L".exe";
    const auto nextFull = dir/next;
    const auto backupFull = dir/backup;
    if (!Write(dir,{app.id,next.c_str()})) return false;
    if (ReplaceFileW(final.c_str(), nextFull.c_str(), backupFull.c_str(), 0, nullptr, nullptr)) return true;
    // Best effort recovery only if this operation moved the old file.
    const DWORD oldPathStatus = GetFileAttributesW(final.c_str());
    if (oldPathStatus == INVALID_FILE_ATTRIBUTES &&
        GetFileAttributesW(backupFull.c_str()) != INVALID_FILE_ATTRIBUTES)
        MoveFileExW(backupFull.c_str(),final.c_str(),MOVEFILE_WRITE_THROUGH);
    DeleteFileW(nextFull.c_str());
    return false;
}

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
    if (verify) return FindResourceW(self,MAKEINTRESOURCEW(wizardId),RT_DIALOG) ? 0 : 3;
    if (stage) return static_cast<int>(StageDriver());
    if (argc != 1) return 2;
    try {
        PWSTR local{};
        if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr, &local))) return 5;
        const std::filesystem::path dir = std::filesystem::path(local) / L"Programs" / L"PaperEX.Caffeine 2.0";
        CoTaskMemFree(local);
        const auto exe = dir / app.name;

        Options options{};
        options.directory=dir.wstring();
        options.upgrade=GetFileAttributesW(exe.c_str())!=INVALID_FILE_ATTRIBUTES;
        if (options.upgrade && !IsProduct(exe)) {
            Show(L"同名文件不能确认为本软件，不会覆盖。\n\n"+exe.wstring(),MB_ICONERROR);
            return 4;
        }
        const auto choice=DialogBoxParamW(self,MAKEINTRESOURCEW(wizardId),nullptr,Wizard,reinterpret_cast<LPARAM>(&options));
        if(choice==-1) return 8;
        if(choice!=IDOK) return 0;
        if(options.upgrade && FindWindowW(L"PaperEX.Caffeine.2.Tray",L"PaperEX.Caffeine")) {
            Show(L"咖啡因还在运行。请只退出咖啡因托盘程序，再重新打开安装向导。PanelSwitch 可以继续运行。",MB_ICONWARNING);
            return 4;
        }
        std::filesystem::create_directories(dir);
        const auto attr=GetFileAttributesW(dir.c_str());
        if(attr==INVALID_FILE_ATTRIBUTES || !(attr&FILE_ATTRIBUTE_DIRECTORY) ||
            (attr&FILE_ATTRIBUTE_REPARSE_POINT) || !InstallApp(dir,options.upgrade)) {
            Show(L"无法安全写入程序，未继续进行驱动或自启设置。\n\n"+exe.wstring(),MB_ICONERROR);
            return 5;
        }
        if (!std::filesystem::exists(dir/upstreamLicense.name) && !Write(dir,upstreamLicense)) {
            Show(L"程序已写入，但未能保存驱动版权声明。驱动未预置。",MB_ICONWARNING);
            return 6;
        }
        const auto com = CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
        std::wstring note;
        bool warning = false;
        if(options.desktop && (FAILED(com) || !install_links::CreateDesktop(exe))) {
            warning=true; note+=L"\n桌面快捷方式未写入（可能已有不同目标的同名快捷方式）。";
        }
        if(options.menu && (FAILED(com) || !install_links::CreateStartMenu(exe))) {
            warning=true; note+=L"\n开始菜单快捷方式未写入。";
        }
        if(options.startup) {
            if(FAILED(com) || !install_links::EnableStartup(exe)) { warning=true; note+=L"\n登录自启未启用。"; }
            else note+=L"\n已启用登录自启（普通权限，启动时不开虚拟屏）。";
        } else note+=L"\n未新增或更改登录自启。";
        if(SUCCEEDED(com)) CoUninitialize();
        if(options.driver) {
            const DWORD code=StartDriverStage();
            if(code){warning=true;note+=L"\n未确认驱动就绪，Windows 返回码："+std::to_wstring(code)+L"。";}
            else note+=L"\n虚拟屏驱动已预置，打开托盘后可手动开启虚拟屏。";
        } else note+=L"\n未更改驱动。";
        if(options.launch) {
            SHELLEXECUTEINFOW exec{};
            exec.cbSize=sizeof(exec);
            exec.fMask=SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
            exec.lpVerb=L"runas";
            exec.lpFile=exe.c_str();
            exec.lpDirectory=dir.c_str();
            exec.nShow=SW_SHOWNORMAL;
            if (!ShellExecuteExW(&exec)) {
                const DWORD why=GetLastError();
                warning=true;
                note += why==ERROR_CANCELLED ? L"\n管理员确认已取消，软件已安装但没有启动。"
                    : L"\n管理员启动未完成，Windows 返回码："+std::to_wstring(why)+L"。";
            } else if (exec.hProcess) {
                if (WaitForSingleObject(exec.hProcess,1200)==WAIT_OBJECT_0) {
                    warning=true; note+=L"\n新进程没有留在托盘，请先退出其他咖啡因实例再试。";
                } else note+=L"\n已以管理员身份启动。";
                CloseHandle(exec.hProcess);
            }
        }
        Show(L"PaperEX.Caffeine 2.0 已写入。"+note+L"\n\n"+exe.wstring(),warning?MB_ICONWARNING:MB_ICONINFORMATION);
        return warning ? 7 : 0;

    } catch (...) { Show(L"安装遇到文件系统错误，现有程序没有被覆盖。", MB_ICONERROR); return 5; }
}

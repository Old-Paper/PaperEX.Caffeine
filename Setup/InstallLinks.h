#pragma once

#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <objbase.h>
#include <filesystem>
#include <memory>
#include <iterator>
#include <cwchar>

#pragma comment(lib, "Ole32.lib")
#pragma comment(lib, "Shell32.lib")
#pragma comment(lib, "Uuid.lib")

namespace install_links {
namespace detail {
using Path = std::filesystem::path;
constexpr wchar_t shortcutName[] = L"PaperEX.Caffeine 2.0.lnk";
constexpr wchar_t shortcutOwner[] = L"PaperEX.Caffeine 2.0 | PaperEX installer managed shortcut";

struct Apartment {
    const HRESULT result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ~Apartment() { if (SUCCEEDED(result)) CoUninitialize(); }
    bool available() const { return SUCCEEDED(result) || result == RPC_E_CHANGED_MODE; }
};
struct Release {
    void operator()(IUnknown* p) const { if (p) p->Release(); }
};
struct CoFree {
    void operator()(wchar_t* p) const { CoTaskMemFree(p); }
};
template <class T>
using ComPtr = std::unique_ptr<T, Release>;

inline ComPtr<IShellLinkW> NewLink() {
    IShellLinkW* raw = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&raw))))
        return {};
    return ComPtr<IShellLinkW>(raw);
}

inline ComPtr<IPersistFile> Persist(IShellLinkW* link) {
    IPersistFile* raw = nullptr;
    if (FAILED(link->QueryInterface(IID_PPV_ARGS(&raw)))) return {};
    return ComPtr<IPersistFile>(raw);
}

// Existing shortcuts are never overwritten. An exact managed link already
// pointing to this app is accepted, but an unrelated or changed link is not.
inline bool SameManagedLink(const Path& linkPath, const Path& exe, bool startup) {
    auto link = NewLink();
    if (!link) return false;
    auto persist = Persist(link.get());
    if (!persist || FAILED(persist->Load(linkPath.c_str(), STGM_READ))) return false;
    wchar_t target[32768]{};
    wchar_t description[256]{};
    wchar_t arguments[64]{};
    if (FAILED(link->GetPath(target, static_cast<int>(std::size(target)), nullptr, SLGP_RAWPATH)) ||
        FAILED(link->GetDescription(description, static_cast<int>(std::size(description)))) ||
        FAILED(link->GetArguments(arguments, static_cast<int>(std::size(arguments)))) ||
        wcscmp(description, shortcutOwner) != 0 ||
        CompareStringOrdinal(target, -1, exe.c_str(), -1, TRUE) != CSTR_EQUAL ||
        arguments[0] != L'\0') return false;
    if (!startup) return true;
    IShellLinkDataList* raw = nullptr;
    if (FAILED(link->QueryInterface(IID_PPV_ARGS(&raw)))) return false;
    ComPtr<IShellLinkDataList> data(raw);
    DWORD flags = 0;
    return SUCCEEDED(data->GetFlags(&flags)) && !(flags & SLDF_RUNAS_USER);
}

inline bool Create(REFKNOWNFOLDERID folderId, const Path& path, bool startup = false) {
    // Reject non-local or relative targets; always point directly to the app.
    if (!path.is_absolute() || path.root_name().native().size() != 2 ||
        path.root_name().native()[1] != L':') return false;
    const Path exe = path.lexically_normal();
    if (CompareStringOrdinal(exe.filename().c_str(), -1, L"PaperEX.Caffeine.exe", -1, TRUE) != CSTR_EQUAL)
        return false;
    const DWORD exeAttrs = GetFileAttributesW(exe.c_str());
    if (exeAttrs == INVALID_FILE_ATTRIBUTES ||
        (exeAttrs & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) return false;
    Apartment apartment;
    if (!apartment.available()) return false;
    PWSTR rawDir = nullptr;
    const HRESULT resolved = SHGetKnownFolderPath(folderId, KF_FLAG_DEFAULT, nullptr, &rawDir);
    std::unique_ptr<wchar_t, CoFree> directory(rawDir);
    if (FAILED(resolved) || !directory) return false;
    const Path root(directory.get());
    const Path linkPath = root / shortcutName;
    if (GetFileAttributesW(linkPath.c_str()) != INVALID_FILE_ATTRIBUTES)
        return SameManagedLink(linkPath, exe, startup);

    auto link = NewLink();
    if (!link || FAILED(link->SetPath(exe.c_str())) || FAILED(link->SetArguments(L"")) ||
        FAILED(link->SetWorkingDirectory(exe.parent_path().c_str())) ||
        FAILED(link->SetDescription(shortcutOwner)) || FAILED(link->SetIconLocation(exe.c_str(), 0)) ||
        FAILED(link->SetShowCmd(SW_SHOWNORMAL))) return false;
    auto persist = Persist(link.get());
    if (!persist) return false;

    // Write only a private temporary file, then publish with no replacement.
    // Even an external shortcut appearing between our checks cannot be erased.
    GUID id{};
    wchar_t uniqueName[40]{};
    if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, uniqueName, static_cast<int>(std::size(uniqueName))))
        return false;
    const Path temp = root / (std::wstring(L".PaperEX-Caffeine-") + uniqueName + L".lnk");
    HANDLE reserved = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (reserved == INVALID_HANDLE_VALUE) return false;
    CloseHandle(reserved);
    const bool saved = SUCCEEDED(persist->Save(temp.c_str(), FALSE));
    if (saved && MoveFileW(temp.c_str(), linkPath.c_str())) return true;
    DeleteFileW(temp.c_str());
    return saved && SameManagedLink(linkPath, exe, startup);
}
}

[[nodiscard]] inline bool CreateDesktop(const std::filesystem::path& exe) {
    return detail::Create(FOLDERID_Desktop, exe);
}
[[nodiscard]] inline bool CreateStartMenu(const std::filesystem::path& exe) {
    return detail::Create(FOLDERID_Programs, exe);
}
[[nodiscard]] inline bool EnableStartup(const std::filesystem::path& exe) {
    return detail::Create(FOLDERID_Startup, exe, true);
}
}

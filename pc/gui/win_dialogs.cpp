#include "win_dialogs.hpp"

#include <shellapi.h>
#include <shobjidl.h>

#include <cstring>

#include "i18n.hpp"

namespace sb::gui {

std::wstring widen(const std::string& utf8) {
    if (utf8.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), &out[0], n);
    return out;
}

std::string narrow(const std::wstring& wide) {
    if (wide.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr,
                                      nullptr);
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), &out[0], n, nullptr, nullptr);
    return out;
}

std::string pickFolder(HWND owner, const std::string& initialUtf8, const std::string& title) {
    std::string result;
    IFileOpenDialog* dialog = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) {
        return result;
    }
    DWORD options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    dialog->SetTitle(widen(title).c_str());

    // Ouvre sur le dossier actuel (ou son parent le plus proche qui existe).
    std::wstring start = widen(initialUtf8);
    while (!start.empty()) {
        const DWORD attrs = GetFileAttributesW(start.c_str());
        if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY)) break;
        const size_t slash = start.find_last_of(L"\\/");
        start = slash == std::wstring::npos ? std::wstring() : start.substr(0, slash);
    }
    if (!start.empty()) {
        IShellItem* folder = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(start.c_str(), nullptr, IID_PPV_ARGS(&folder)))) {
            dialog->SetFolder(folder);
            folder->Release();
        }
    }

    if (SUCCEEDED(dialog->Show(owner))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dialog->GetResult(&item))) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                result = narrow(path);
                CoTaskMemFree(path);
            }
            item->Release();
        }
    }
    dialog->Release();
    return result;
}

std::string pickImageFile(HWND owner) {
    std::string result;
    IFileOpenDialog* dialog = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) {
        return result;
    }
    DWORD options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST);
    dialog->SetTitle(widen(tr("Game icon")).c_str());
    const std::wstring images = widen(tr("Images")), all = widen(tr("All files"));
    const COMDLG_FILTERSPEC filters[] = {{images.c_str(), L"*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.tif;*.tiff;*.ico"},
                                         {all.c_str(), L"*.*"}};
    dialog->SetFileTypes(2, filters);
    if (SUCCEEDED(dialog->Show(owner))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dialog->GetResult(&item))) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                result = narrow(path);
                CoTaskMemFree(path);
            }
            item->Release();
        }
    }
    dialog->Release();
    return result;
}

bool openInExplorer(const std::string& utf8) {
    const std::wstring path = widen(utf8);
    const DWORD attrs = GetFileAttributesW(path.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY)) return false;
    ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    return true;
}

bool openWebPage(const std::string& url) {
    // Jamais un fichier ni un programme : une adresse https:// simple, sans espace ni guillemet.
    if (url.rfind("https://", 0) != 0 || url.size() > 200) return false;
    for (unsigned char c : url) {
        if (c <= 0x20 || c >= 0x7F || c == '"' || c == '\\') return false;
    }
    const std::wstring wide = widen(url);
    return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", wide.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) > 32;
}

bool copyToClipboard(HWND owner, const std::string& utf8) {
    const std::wstring wide = widen(utf8);
    const size_t bytes = (wide.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!mem) return false;
    void* dst = GlobalLock(mem);
    if (!dst) {
        GlobalFree(mem);
        return false;
    }
    std::memcpy(dst, wide.c_str(), bytes);
    GlobalUnlock(mem);
    // Une autre application peut garder le presse-papiers un court instant : quelques essais.
    bool open = false;
    for (int i = 0; i < 5 && !open; ++i) {
        open = OpenClipboard(owner) != FALSE;
        if (!open) Sleep(10);
    }
    if (!open) {
        GlobalFree(mem);
        return false;
    }
    const bool ok = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, mem) != nullptr;
    CloseClipboard();
    if (!ok) GlobalFree(mem);  // sinon, la mémoire appartient maintenant au presse-papiers
    return ok;
}

}  // namespace sb::gui

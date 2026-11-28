#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <commctrl.h>
#include <compressapi.h>
#include <dwmapi.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>

#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

#include "payload_format.hpp"
#include "setup_resource.h"
#include "storygraph/utf8_path.hpp"

#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif

namespace {

constexpr int IDC_PATH_EDIT = 1001;
constexpr int IDC_BROWSE_BTN = 1002;
constexpr int IDC_CHK_DESKTOP = 1003;
constexpr int IDC_CHK_STARTMENU = 1004;
constexpr int IDC_CHK_LAUNCH = 1005;
constexpr int IDC_WV2_LABEL = 1006;
constexpr int IDC_PROGRESS = 1007;
constexpr int IDC_STATUS_LABEL = 1008;
constexpr int IDC_INSTALL_BTN = 1009;
constexpr int IDC_CANCEL_BTN = 1010;

constexpr UINT WM_APP_PROGRESS = WM_APP + 10;
constexpr UINT WM_APP_DONE = WM_APP + 11;

struct InstallRequest {
    std::wstring install_dir;
    bool create_desktop = true;
    bool create_start_menu = true;
    bool test_mode = false;
};

struct InstallOutcome {
    bool ok = false;
    std::wstring error_msg;
    std::wstring installed_exe;
    bool webview2_ok = true;
};

std::wstring to_lower_copy(std::wstring s) {
    for (wchar_t& c : s) {
        c = static_cast<wchar_t>(std::towlower(c));
    }
    return s;
}

std::wstring get_self_exe_path() {
    std::vector<wchar_t> buf(MAX_PATH * 4, L'\0');
    DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    return std::wstring(buf.data(), len);
}

std::wstring detect_webview2_version() {
    const wchar_t* subkeys[] = {
        L"SOFTWARE\\WOW6432Node\\Microsoft\\EdgeUpdate\\Clients\\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}",
        L"SOFTWARE\\Microsoft\\EdgeUpdate\\Clients\\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}",
    };
    HKEY roots[] = {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER};
    for (HKEY root : roots) {
        for (const wchar_t* sub : subkeys) {
            wchar_t val[128] = {};
            DWORD cb = sizeof(val);
            if (RegGetValueW(root, sub, L"pv", RRF_RT_REG_SZ, nullptr, val, &cb) == ERROR_SUCCESS) {
                std::wstring ver(val);
                if (!ver.empty() && ver != L"0.0.0.0") return ver;
            }
        }
    }
    return L"";
}

std::wstring get_known_folder(REFKNOWNFOLDERID fid) {
    PWSTR p = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(fid, 0, nullptr, &p)) && p) {
        out = p;
        CoTaskMemFree(p);
    }
    return out;
}

std::wstring default_install_dir() {
    std::wstring local = get_known_folder(FOLDERID_LocalAppData);
    if (local.empty()) return L"C:\\StoryGraphStudio";
    return (std::filesystem::path(local) / L"Programs" / L"StoryGraphStudio").wstring();
}

std::wstring pick_folder_dialog(HWND owner, const std::wstring& init_dir) {
    IFileOpenDialog* dlg = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) || !dlg) {
        return L"";
    }
    DWORD opts = 0;
    if (SUCCEEDED(dlg->GetOptions(&opts))) {
        dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    }
    dlg->SetTitle(L"选择 StoryGraph Studio 安装文件夹");
    if (!init_dir.empty() && std::filesystem::exists(init_dir)) {
        IShellItem* init_item = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(init_dir.c_str(), nullptr, IID_PPV_ARGS(&init_item))) && init_item) {
            dlg->SetFolder(init_item);
            init_item->Release();
        }
    }
    std::wstring res;
    if (SUCCEEDED(dlg->Show(owner))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dlg->GetResult(&item)) && item) {
            PWSTR p = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p)) && p) {
                res = p;
                CoTaskMemFree(p);
            }
            item->Release();
        }
    }
    dlg->Release();
    return res;
}

bool create_shortcut(
    const std::wstring& lnk_path,
    const std::wstring& target_exe,
    const std::wstring& args,
    const std::wstring& work_dir,
    const std::wstring& icon_path,
    const std::wstring& desc) {
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(lnk_path).parent_path(), ec);

    IShellLinkW* psl = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&psl))) || !psl) {
        return false;
    }
    psl->SetPath(target_exe.c_str());
    if (!args.empty()) psl->SetArguments(args.c_str());
    if (!work_dir.empty()) psl->SetWorkingDirectory(work_dir.c_str());
    if (!icon_path.empty()) psl->SetIconLocation(icon_path.c_str(), 0);
    if (!desc.empty()) psl->SetDescription(desc.c_str());

    IPersistFile* ppf = nullptr;
    bool ok = false;
    if (SUCCEEDED(psl->QueryInterface(IID_PPV_ARGS(&ppf))) && ppf) {
        ok = SUCCEEDED(ppf->Save(lnk_path.c_str(), TRUE));
        ppf->Release();
    }
    psl->Release();
    return ok;
}

bool write_uninstall_registry(const std::filesystem::path& install_dir, uint64_t total_raw_bytes) {
    HKEY hKey = nullptr;
    const wchar_t* subkey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\StoryGraphStudio";
    if (RegCreateKeyExW(HKEY_CURRENT_USER, subkey, 0, nullptr, REG_OPTION_NON_VOLATILE, KEY_WRITE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
        return false;
    }

    auto set_sz = [&](const wchar_t* name, const std::wstring& val) {
        RegSetValueExW(hKey, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(val.c_str()),
                       static_cast<DWORD>((val.size() + 1) * sizeof(wchar_t)));
    };
    auto set_dw = [&](const wchar_t* name, DWORD val) {
        RegSetValueExW(hKey, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&val), sizeof(val));
    };

    std::wstring exe_path = (install_dir / L"StoryGraphStudio.exe").wstring();
    std::wstring uninst_cmd = L"\"" + (install_dir / L"Uninstall.exe").wstring() + L"\" --uninstall";

    set_sz(L"DisplayName", L"StoryGraph Studio");
    set_sz(L"DisplayVersion", L"0.2.3");
    set_sz(L"Publisher", L"StoryGraph Studio");
    set_sz(L"DisplayIcon", exe_path + L",0");
    set_sz(L"InstallLocation", install_dir.wstring());
    set_sz(L"UninstallString", uninst_cmd);
    set_sz(L"QuietUninstallString", uninst_cmd);
    set_dw(L"NoModify", 1);
    set_dw(L"NoRepair", 1);
    set_dw(L"EstimatedSize", static_cast<DWORD>(std::max<uint64_t>(1, total_raw_bytes / 1024)));

    RegCloseKey(hKey);
    return true;
}

bool is_safe_rel_path(const std::string& rel) {
    if (rel.empty()) return false;
    if (rel[0] == '/' || rel[0] == '\\') return false;
    if (rel.find(':') != std::string::npos) return false;
    if (rel.find("..") != std::string::npos) return false;
    return true;
}

InstallOutcome perform_install(const InstallRequest& req, HWND notify_hwnd) {
    InstallOutcome out;
    if (req.install_dir.empty()) {
        out.error_msg = L"安装路径不能为空。";
        return out;
    }

    HMODULE hMod = GetModuleHandleW(nullptr);
    HRSRC hRes = FindResourceW(hMod, MAKEINTRESOURCEW(IDR_PAYLOAD), RT_RCDATA);
    if (!hRes) {
        out.error_msg = L"安装包内未找到压缩资源载荷 (IDR_PAYLOAD)。";
        return out;
    }
    DWORD res_size = SizeofResource(hMod, hRes);
    HGLOBAL hLoaded = LoadResource(hMod, hRes);
    const uint8_t* res_bytes = hLoaded ? static_cast<const uint8_t*>(LockResource(hLoaded)) : nullptr;
    const bool is_lzms = (res_bytes && res_size >= 12 &&
        std::memcmp(res_bytes, storygraph::installer::kPayloadMagic, 4) == 0);
    const bool is_raw = (res_bytes && res_size >= 12 &&
        std::memcmp(res_bytes, storygraph::installer::kRawPayloadMagic, 4) == 0);
    if (!is_lzms && !is_raw) {
        out.error_msg = L"安装包载荷格式无效或已损坏。";
        return out;
    }

    size_t hdr_off = 4;
    uint64_t raw_size = 0;
    if (!storygraph::installer::read_u64(res_bytes, res_size, hdr_off, raw_size) || raw_size == 0) {
        out.error_msg = L"安装包载荷头长度无效。";
        return out;
    }

    std::vector<uint8_t> raw(static_cast<size_t>(raw_size));
    if (is_raw) {
        if (static_cast<uint64_t>(res_size - 12) < raw_size) {
            out.error_msg = L"安装包载荷数据不完整。";
            return out;
        }
        std::memcpy(raw.data(), const_cast<void*>(static_cast<const void*>(res_bytes + 12)), static_cast<size_t>(raw_size));
    } else {
        DECOMPRESSOR_HANDLE decomp = nullptr;
        if (!CreateDecompressor(COMPRESS_ALGORITHM_LZMS, nullptr, &decomp)) {
            out.error_msg = L"初始化 Windows LZMS 解压器失败。";
            return out;
        }
        SIZE_T decomp_actual = 0;
        BOOL dec_ok = Decompress(
            decomp,
            const_cast<void*>(static_cast<const void*>(res_bytes + 12)),
            static_cast<SIZE_T>(res_size - 12),
            raw.data(),
            raw.size(),
            &decomp_actual);
        CloseDecompressor(decomp);

        if (!dec_ok || decomp_actual != raw.size()) {
            out.error_msg = L"解压安装包数据失败（可能文件已损坏）。";
            return out;
        }
    }

    size_t off = 0;
    uint32_t file_count = 0;
    if (!storygraph::installer::read_u32(raw.data(), raw.size(), off, file_count) || file_count == 0) {
        out.error_msg = L"归档文件计数无效。";
        return out;
    }

    std::filesystem::path dest_root(req.install_dir);
    std::error_code ec;
    std::filesystem::create_directories(dest_root, ec);
    if (ec) {
        out.error_msg = L"无法创建安装目录：\n" + req.install_dir;
        return out;
    }

    for (uint32_t i = 0; i < file_count; ++i) {
        uint32_t path_len = 0;
        if (!storygraph::installer::read_u32(raw.data(), raw.size(), off, path_len) || off + path_len > raw.size()) {
            out.error_msg = L"归档路径解析越界。";
            return out;
        }
        std::string rel_utf8(reinterpret_cast<const char*>(raw.data() + off), path_len);
        off += path_len;

        uint64_t data_len = 0;
        if (!storygraph::installer::read_u64(raw.data(), raw.size(), off, data_len) || off + data_len > raw.size()) {
            out.error_msg = L"归档内容解析越界。";
            return out;
        }
        if (!is_safe_rel_path(rel_utf8)) {
            out.error_msg = L"检测到不安全的归档路径。";
            return out;
        }

        std::filesystem::path target = dest_root / storygraph::path_from_utf8(rel_utf8);
        std::filesystem::create_directories(target.parent_path(), ec);

        std::ofstream ofs(target, std::ios::binary | std::ios::trunc);
        if (!ofs) {
            out.error_msg = L"无法写入文件：\n" + target.wstring() + L"\n\n如果 StoryGraph Studio 正在运行，请先关闭后重试。";
            return out;
        }
        if (data_len > 0) {
            ofs.write(reinterpret_cast<const char*>(raw.data() + off), static_cast<std::streamsize>(data_len));
            if (!ofs.good()) {
                out.error_msg = L"写入文件时发生磁盘错误：\n" + target.wstring();
                return out;
            }
        }
        off += static_cast<size_t>(data_len);

        if (notify_hwnd) {
            int pct = static_cast<int>(((i + 1) * 85) / file_count);
            PostMessageW(notify_hwnd, WM_APP_PROGRESS, static_cast<WPARAM>(pct), 0);
        }
    }

    // 复制自身为卸载程序 Uninstall.exe
    std::wstring self_exe = get_self_exe_path();
    std::filesystem::path uninst_path = dest_root / L"Uninstall.exe";
    CopyFileW(self_exe.c_str(), uninst_path.c_str(), FALSE);

    std::wstring app_exe = (dest_root / L"StoryGraphStudio.exe").wstring();
    if (!req.test_mode) {
        if (req.create_desktop) {
            std::wstring desk = get_known_folder(FOLDERID_Desktop);
            if (!desk.empty()) {
                create_shortcut(
                    (std::filesystem::path(desk) / L"StoryGraph Studio.lnk").wstring(),
                    app_exe,
                    L"",
                    dest_root.wstring(),
                    app_exe,
                    L"StoryGraph Studio - AI 长篇小说图谱创作工具");
            }
        }
        if (req.create_start_menu) {
            std::wstring progs = get_known_folder(FOLDERID_Programs);
            if (!progs.empty()) {
                std::filesystem::path sm_dir = std::filesystem::path(progs) / L"StoryGraph Studio";
                create_shortcut(
                    (sm_dir / L"StoryGraph Studio.lnk").wstring(),
                    app_exe,
                    L"",
                    dest_root.wstring(),
                    app_exe,
                    L"启动 StoryGraph Studio");
                create_shortcut(
                    (sm_dir / L"卸载 StoryGraph Studio.lnk").wstring(),
                    uninst_path.wstring(),
                    L"--uninstall",
                    dest_root.wstring(),
                    uninst_path.wstring(),
                    L"卸载 StoryGraph Studio");
            }
        }
        write_uninstall_registry(dest_root, raw_size);
    }

    if (notify_hwnd) {
        PostMessageW(notify_hwnd, WM_APP_PROGRESS, 100, 0);
    }

    out.ok = true;
    out.installed_exe = app_exe;
    out.webview2_ok = !detect_webview2_version().empty();
    return out;
}

int run_uninstall(bool test_mode, const std::wstring& dir_override) {
    std::wstring self_exe = get_self_exe_path();
    std::filesystem::path install_dir = dir_override.empty()
                                            ? std::filesystem::path(self_exe).parent_path()
                                            : std::filesystem::path(dir_override);

    if (!test_mode) {
        int ans = MessageBoxW(
            nullptr,
            (L"确定要卸载 StoryGraph Studio 吗？\n\n安装位置：" + install_dir.wstring() +
             L"\n\n提示：卸载只会移除程序本体、快捷方式与卸载信息，您的所有小说工程与工作区文件夹都将完整保留。").c_str(),
            L"StoryGraph Studio — 卸载确认",
            MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2);
        if (ans != IDYES) return 0;
    }

    std::error_code ec;
    std::filesystem::path app_exe = install_dir / L"StoryGraphStudio.exe";
    if (!test_mode && std::filesystem::exists(app_exe, ec)) {
        if (!DeleteFileW(app_exe.c_str())) {
            MessageBoxW(
                nullptr,
                L"无法删除 StoryGraphStudio.exe，程序可能正在运行。\n请先关闭 StoryGraph Studio 后再重新卸载。",
                L"StoryGraph Studio — 卸载中止",
                MB_OK | MB_ICONWARNING);
            return 1;
        }
    }

    if (!test_mode) {
        std::wstring desk = get_known_folder(FOLDERID_Desktop);
        if (!desk.empty()) {
            std::filesystem::remove(std::filesystem::path(desk) / L"StoryGraph Studio.lnk", ec);
        }
        std::wstring progs = get_known_folder(FOLDERID_Programs);
        if (!progs.empty()) {
            std::filesystem::remove_all(std::filesystem::path(progs) / L"StoryGraph Studio", ec);
        }
        RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\StoryGraphStudio");
    }

    std::filesystem::remove(app_exe, ec);
    std::filesystem::remove(install_dir / L"WebView2Loader.dll", ec);
    std::filesystem::remove(install_dir / L"README.md", ec);
    std::filesystem::remove_all(install_dir / L"ui", ec);

    std::filesystem::path self_p(self_exe);
    std::filesystem::path uninst_in_dir = install_dir / L"Uninstall.exe";
    if (to_lower_copy(self_p.wstring()) == to_lower_copy(uninst_in_dir.wstring())) {
        std::wstring cmd = L"cmd.exe /C ping 127.0.0.1 -n 2 > nul & del /f /q \"" +
                           self_p.wstring() + L"\" & rmdir \"" + install_dir.wstring() + L"\"";
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION pi{};
        if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
            CloseHandle(pi.hProcess);
            CloseHandle(pi.hThread);
        }
    } else {
        std::filesystem::remove(uninst_in_dir, ec);
        std::filesystem::remove(install_dir, ec);
    }

    if (!test_mode) {
        MessageBoxW(
            nullptr,
            L"StoryGraph Studio 已成功卸载。\n您的小说工作区数据未受影响。",
            L"StoryGraph Studio — 卸载完成",
            MB_OK | MB_ICONINFORMATION);
    }
    return 0;
}

class SetupWizard {
public:
    explicit SetupWizard(HINSTANCE hInst) : hInst_(hInst) {
        body_brush_ = CreateSolidBrush(RGB(246, 248, 252));
    }

    ~SetupWizard() {
        if (font_normal_) DeleteObject(font_normal_);
        if (font_bold_) DeleteObject(font_bold_);
        if (font_sub_) DeleteObject(font_sub_);
        if (body_brush_) DeleteObject(body_brush_);
    }

    int run(int nCmdShow) {
        INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES};
        InitCommonControlsEx(&icc);

        const wchar_t* cls = L"StoryGraphStudioSetupWnd";
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = SetupWizard::WndProc;
        wc.hInstance = hInst_;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        icon_ = LoadIconW(hInst_, MAKEINTRESOURCEW(IDI_SETUP_ICON));
        wc.hIcon = icon_;
        wc.hIconSm = icon_;
        wc.hbrBackground = body_brush_;
        wc.lpszClassName = cls;
        RegisterClassExW(&wc);

        int dpi = GetDpiForSystem();
        auto S = [dpi](int v) { return MulDiv(v, dpi, 96); };
        dpi_ = dpi;

        int win_w = S(560);
        int win_h = S(420);
        RECT rc{0, 0, win_w, win_h};
        DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
        AdjustWindowRectEx(&rc, style, FALSE, 0);

        int full_w = rc.right - rc.left;
        int full_h = rc.bottom - rc.top;
        int x = std::max(0, (GetSystemMetrics(SM_CXSCREEN) - full_w) / 2);
        int y = std::max(0, (GetSystemMetrics(SM_CYSCREEN) - full_h) / 2);

        hwnd_ = CreateWindowExW(
            0, cls, L"StoryGraph Studio v0.2.3 安装向导", style,
            x, y, full_w, full_h, nullptr, nullptr, hInst_, this);
        if (!hwnd_) return 1;

        BOOL dark = TRUE;
        DwmSetWindowAttribute(hwnd_, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));

        ShowWindow(hwnd_, nCmdShow);
        UpdateWindow(hwnd_);

        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0)) {
            if (!IsDialogMessageW(hwnd_, &msg)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
        return static_cast<int>(msg.wParam);
    }

private:
    HINSTANCE hInst_ = nullptr;
    HWND hwnd_ = nullptr;
    HICON icon_ = nullptr;
    HBRUSH body_brush_ = nullptr;
    HFONT font_normal_ = nullptr;
    HFONT font_bold_ = nullptr;
    HFONT font_sub_ = nullptr;
    int dpi_ = 96;
    bool installing_ = false;
    bool launch_after_ = true;
    bool wv2_ok_ = true;

    HWND path_edit_ = nullptr;
    HWND browse_btn_ = nullptr;
    HWND chk_desktop_ = nullptr;
    HWND chk_startmenu_ = nullptr;
    HWND chk_launch_ = nullptr;
    HWND wv2_label_ = nullptr;
    HWND progress_ = nullptr;
    HWND status_label_ = nullptr;
    HWND install_btn_ = nullptr;
    HWND cancel_btn_ = nullptr;

    int S(int v) const { return MulDiv(v, dpi_, 96); }

    void create_controls() {
        font_normal_ = CreateFontW(-S(13), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                   DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
        font_bold_ = CreateFontW(-S(18), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                 DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
        font_sub_ = CreateFontW(-S(12), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");

        auto add = [&](const wchar_t* cls, const wchar_t* text, DWORD st, DWORD ex, int x, int y, int w, int h, int id) -> HWND {
            HWND hw = CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | st,
                                      S(x), S(y), S(w), S(h), hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hInst_, nullptr);
            SendMessageW(hw, WM_SETFONT, reinterpret_cast<WPARAM>(font_normal_), TRUE);
            return hw;
        };

        add(L"STATIC", L"目标安装文件夹（默认无需管理员权限，支持中文路径）：", 0, 0, 24, 108, 510, 20, 0);

        path_edit_ = add(L"EDIT", default_install_dir().c_str(), WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE,
                         24, 132, 418, 28, IDC_PATH_EDIT);
        browse_btn_ = add(L"BUTTON", L"浏览...", WS_TABSTOP | BS_PUSHBUTTON, 0,
                          450, 132, 86, 28, IDC_BROWSE_BTN);

        chk_desktop_ = add(L"BUTTON", L"创建桌面快捷方式", WS_TABSTOP | BS_AUTOCHECKBOX, 0,
                           24, 176, 240, 22, IDC_CHK_DESKTOP);
        chk_startmenu_ = add(L"BUTTON", L"创建开始菜单快捷方式与卸载入口", WS_TABSTOP | BS_AUTOCHECKBOX, 0,
                             24, 204, 300, 22, IDC_CHK_STARTMENU);
        chk_launch_ = add(L"BUTTON", L"安装完成后立即启动 StoryGraph Studio", WS_TABSTOP | BS_AUTOCHECKBOX, 0,
                          24, 232, 320, 22, IDC_CHK_LAUNCH);
        SendMessageW(chk_desktop_, BM_SETCHECK, BST_CHECKED, 0);
        SendMessageW(chk_startmenu_, BM_SETCHECK, BST_CHECKED, 0);
        SendMessageW(chk_launch_, BM_SETCHECK, BST_CHECKED, 0);

        std::wstring wv2_ver = detect_webview2_version();
        wv2_ok_ = !wv2_ver.empty();
        std::wstring wv2_text = wv2_ver.empty()
                                    ? L"⚠ 未检测到 Microsoft Edge WebView2 运行时，安装后可一键打开下载页。"
                                    : (L"✓ 运行环境检测：Microsoft Edge WebView2 已就绪 (" + wv2_ver + L") · 免装 VC++ 运行库");
        wv2_label_ = add(L"STATIC", wv2_text.c_str(), 0, 0, 24, 268, 512, 20, IDC_WV2_LABEL);

        progress_ = add(PROGRESS_CLASSW, L"", PBS_SMOOTH, 0, 24, 300, 512, 18, IDC_PROGRESS);
        SendMessageW(progress_, PBM_SETRANGE, 0, MAKELPARAM(0, 100));

        status_label_ = add(L"STATIC", L"准备就绪，点击「立即安装」开始部署。", 0, 0, 24, 326, 512, 20, IDC_STATUS_LABEL);

        install_btn_ = add(L"BUTTON", L"立即安装", WS_TABSTOP | BS_DEFPUSHBUTTON, 0,
                           336, 364, 104, 32, IDC_INSTALL_BTN);
        cancel_btn_ = add(L"BUTTON", L"取消", WS_TABSTOP | BS_PUSHBUTTON, 0,
                          448, 364, 88, 32, IDC_CANCEL_BTN);
    }

    void paint_header(HDC hdc) {
        RECT rc{};
        GetClientRect(hwnd_, &rc);
        int hdr_h = S(88);

        // 顶部深蓝靛青渐变横幅
        TRIVERTEX verts[2]{};
        verts[0].x = 0;
        verts[0].y = 0;
        verts[0].Red = 15 << 8;
        verts[0].Green = 23 << 8;
        verts[0].Blue = 42 << 8;
        verts[0].Alpha = 0;

        verts[1].x = rc.right;
        verts[1].y = hdr_h;
        verts[1].Red = 30 << 8;
        verts[1].Green = 41 << 8;
        verts[1].Blue = 79 << 8;
        verts[1].Alpha = 0;

        GRADIENT_RECT gr{0, 1};
        GdiGradientFill(hdc, verts, 2, &gr, 1, GRADIENT_FILL_RECT_H);

        if (icon_) {
            DrawIconEx(hdc, S(24), S(20), icon_, S(48), S(48), 0, nullptr, DI_NORMAL);
        }

        SetBkMode(hdc, TRANSPARENT);
        HFONT old_f = static_cast<HFONT>(SelectObject(hdc, font_bold_));
        SetTextColor(hdc, RGB(248, 250, 252));
        RECT t_rc{S(86), S(20), rc.right - S(20), S(46)};
        DrawTextW(hdc, L"StoryGraph Studio v0.2.3", -1, &t_rc, DT_LEFT | DT_SINGLELINE);

        SelectObject(hdc, font_sub_);
        SetTextColor(hdc, RGB(147, 197, 253));
        RECT s_rc{S(86), S(49), rc.right - S(20), S(72)};
        DrawTextW(hdc, L"图谱驱动型 AI 长篇小说创作桌面软件 · C++20 原生零依赖安装向导", -1, &s_rc, DT_LEFT | DT_SINGLELINE);
        SelectObject(hdc, old_f);

        HPEN pen = CreatePen(PS_SOLID, 1, RGB(220, 226, 236));
        HPEN old_p = static_cast<HPEN>(SelectObject(hdc, pen));
        MoveToEx(hdc, 0, hdr_h, nullptr);
        LineTo(hdc, rc.right, hdr_h);
        SelectObject(hdc, old_p);
        DeleteObject(pen);
    }

    void begin_install() {
        if (installing_) return;
        wchar_t path_buf[MAX_PATH * 4]{};
        GetWindowTextW(path_edit_, path_buf, MAX_PATH * 4);
        std::wstring dir(path_buf);
        while (!dir.empty() && (dir.back() == L' ' || dir.back() == L'\t')) dir.pop_back();
        if (dir.empty()) {
            MessageBoxW(hwnd_, L"请先指定安装文件夹路径。", L"提示", MB_OK | MB_ICONWARNING);
            return;
        }

        installing_ = true;
        launch_after_ = (SendMessageW(chk_launch_, BM_GETCHECK, 0, 0) == BST_CHECKED);

        EnableWindow(path_edit_, FALSE);
        EnableWindow(browse_btn_, FALSE);
        EnableWindow(chk_desktop_, FALSE);
        EnableWindow(chk_startmenu_, FALSE);
        EnableWindow(chk_launch_, FALSE);
        EnableWindow(install_btn_, FALSE);
        EnableWindow(cancel_btn_, FALSE);
        SetWindowTextW(status_label_, L"正在解压并写入程序文件，请稍候...");

        InstallRequest req;
        req.install_dir = dir;
        req.create_desktop = (SendMessageW(chk_desktop_, BM_GETCHECK, 0, 0) == BST_CHECKED);
        req.create_start_menu = (SendMessageW(chk_startmenu_, BM_GETCHECK, 0, 0) == BST_CHECKED);
        req.test_mode = false;

        HWND hw = hwnd_;
        std::thread([req, hw]() {
            CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            auto* outcome = new InstallOutcome(perform_install(req, hw));
            CoUninitialize();
            PostMessageW(hw, WM_APP_DONE, 0, reinterpret_cast<LPARAM>(outcome));
        }).detach();
    }

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        SetupWizard* self = nullptr;
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            self = static_cast<SetupWizard*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            self->hwnd_ = hwnd;
        } else {
            self = reinterpret_cast<SetupWizard*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        }

        if (self) {
            switch (msg) {
                case WM_CREATE:
                    self->create_controls();
                    return 0;

                case WM_PAINT: {
                    PAINTSTRUCT ps{};
                    HDC hdc = BeginPaint(hwnd, &ps);
                    self->paint_header(hdc);
                    EndPaint(hwnd, &ps);
                    return 0;
                }

                case WM_CTLCOLORSTATIC: {
                    HDC hdc = reinterpret_cast<HDC>(wParam);
                    HWND ctrl = reinterpret_cast<HWND>(lParam);
                    SetBkMode(hdc, TRANSPARENT);
                    if (ctrl == self->wv2_label_) {
                        SetTextColor(hdc, self->wv2_ok_ ? RGB(5, 150, 105) : RGB(180, 83, 9));
                    } else {
                        SetTextColor(hdc, RGB(30, 41, 59));
                    }
                    return reinterpret_cast<LRESULT>(self->body_brush_);
                }

                case WM_COMMAND: {
                    int id = LOWORD(wParam);
                    if (id == IDC_BROWSE_BTN) {
                        wchar_t cur[MAX_PATH * 4]{};
                        GetWindowTextW(self->path_edit_, cur, MAX_PATH * 4);
                        std::wstring picked = pick_folder_dialog(hwnd, cur);
                        if (!picked.empty()) {
                            std::filesystem::path p(picked);
                            if (to_lower_copy(p.filename().wstring()) != L"storygraphstudio") {
                                p /= L"StoryGraphStudio";
                            }
                            SetWindowTextW(self->path_edit_, p.wstring().c_str());
                        }
                        return 0;
                    }
                    if (id == IDC_INSTALL_BTN) {
                        self->begin_install();
                        return 0;
                    }
                    if (id == IDC_CANCEL_BTN) {
                        SendMessageW(hwnd, WM_CLOSE, 0, 0);
                        return 0;
                    }
                    break;
                }

                case WM_APP_PROGRESS:
                    SendMessageW(self->progress_, PBM_SETPOS, wParam, 0);
                    return 0;

                case WM_APP_DONE: {
                    std::unique_ptr<InstallOutcome> out(reinterpret_cast<InstallOutcome*>(lParam));
                    self->installing_ = false;
                    if (!out->ok) {
                        SetWindowTextW(self->status_label_, L"安装失败，请检查提示信息。");
                        EnableWindow(self->path_edit_, TRUE);
                        EnableWindow(self->browse_btn_, TRUE);
                        EnableWindow(self->chk_desktop_, TRUE);
                        EnableWindow(self->chk_startmenu_, TRUE);
                        EnableWindow(self->chk_launch_, TRUE);
                        EnableWindow(self->install_btn_, TRUE);
                        EnableWindow(self->cancel_btn_, TRUE);
                        MessageBoxW(hwnd, out->error_msg.c_str(), L"StoryGraph Studio — 安装失败", MB_OK | MB_ICONERROR);
                        return 0;
                    }

                    SetWindowTextW(self->status_label_, L"安装完成！");
                    if (!out->webview2_ok) {
                        int go = MessageBoxW(
                            hwnd,
                            L"StoryGraph Studio 已安装成功！\n\n但未检测到 Microsoft Edge WebView2 运行时，启动软件需要该组件。\n是否立即打开微软官方下载页面安装 WebView2？",
                            L"StoryGraph Studio — 安装完成",
                            MB_YESNO | MB_ICONWARNING);
                        if (go == IDYES) {
                            ShellExecuteW(nullptr, L"open", L"https://developer.microsoft.com/zh-cn/microsoft-edge/webview2/", nullptr, nullptr, SW_SHOWNORMAL);
                        }
                    } else if (self->launch_after_) {
                        MessageBoxW(hwnd, L"StoryGraph Studio v0.2.3 安装成功！\n点击确定将立即启动软件。", L"StoryGraph Studio — 安装完成", MB_OK | MB_ICONINFORMATION);
                        ShellExecuteW(nullptr, L"open", out->installed_exe.c_str(), nullptr,
                                      std::filesystem::path(out->installed_exe).parent_path().c_str(), SW_SHOWNORMAL);
                    } else {
                        MessageBoxW(hwnd, L"StoryGraph Studio v0.2.3 安装成功！\n可通过桌面或开始菜单快捷方式随时打开。", L"StoryGraph Studio — 安装完成", MB_OK | MB_ICONINFORMATION);
                    }
                    DestroyWindow(hwnd);
                    return 0;
                }

                case WM_CLOSE:
                    if (self->installing_) return 0;
                    DestroyWindow(hwnd);
                    return 0;

                case WM_DESTROY:
                    PostQuitMessage(0);
                    return 0;
            }
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
};

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR, int nCmdShow) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool uninstall_mode = false;
    bool test_mode = false;
    std::wstring dir_override;

    std::wstring self_name = to_lower_copy(std::filesystem::path(get_self_exe_path()).filename().wstring());
    if (self_name == L"uninstall.exe") uninstall_mode = true;

    for (int i = 1; i < argc; ++i) {
        std::wstring a = argv[i];
        if (a == L"--uninstall") uninstall_mode = true;
        else if (a == L"--test-mode") test_mode = true;
        else if (a == L"--dir" && i + 1 < argc) dir_override = argv[++i];
    }
    if (argv) LocalFree(argv);

    int exit_code = 0;
    if (uninstall_mode) {
        exit_code = run_uninstall(test_mode, dir_override);
    } else if (test_mode) {
        InstallRequest req;
        req.install_dir = dir_override.empty() ? default_install_dir() : dir_override;
        req.create_desktop = false;
        req.create_start_menu = false;
        req.test_mode = true;
        InstallOutcome res = perform_install(req, nullptr);
        exit_code = res.ok ? 0 : 2;
    } else {
        SetupWizard wizard(hInstance);
        exit_code = wizard.run(nCmdShow);
    }

    CoUninitialize();
    return exit_code;
}

#include "webview_host.hpp"
#include "resource.h"
#include "storygraph/utf8_path.hpp"

#include <dwmapi.h>
#include <shlobj.h>

#include <filesystem>
#include <vector>

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif

namespace storygraph::win32 {

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

WebViewHost::WebViewHost(HINSTANCE hInstance, std::shared_ptr<AppBackend> backend)
    : hInstance_(hInstance), backend_(std::move(backend)) {
    bg_brush_ = CreateSolidBrush(RGB(11, 15, 23));
}

WebViewHost::~WebViewHost() {
    if (bg_brush_) {
        DeleteObject(bg_brush_);
        bg_brush_ = nullptr;
    }
}

std::wstring WebViewHost::resolve_ui_dir() const {
    std::vector<wchar_t> buf(MAX_PATH * 4, L'\0');
    DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    std::filesystem::path exe_dir = std::filesystem::path(std::wstring(buf.data(), len)).parent_path();
    std::filesystem::path ui_dir = exe_dir / L"ui";
    return ui_dir.wstring();
}

std::wstring WebViewHost::resolve_user_data_dir() const {
    PWSTR local_app_data = nullptr;
    std::filesystem::path base;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local_app_data)) && local_app_data) {
        base = std::filesystem::path(local_app_data);
        CoTaskMemFree(local_app_data);
    } else {
        base = std::filesystem::temp_directory_path();
    }
    return (base / L"StoryGraphStudio" / L"WebView2Data").wstring();
}

bool WebViewHost::create_and_show(int nCmdShow) {
    const wchar_t* cls_name = L"StoryGraphStudioWindowClass";

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WebViewHost::WndProc;
    wc.hInstance = hInstance_;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    HICON app_icon = LoadIconW(hInstance_, MAKEINTRESOURCEW(IDI_APPICON));
    wc.hIcon = app_icon ? app_icon : LoadIconW(nullptr, IDI_APPLICATION);
    wc.hIconSm = app_icon ? app_icon : LoadIconW(nullptr, IDI_APPLICATION);
    wc.hbrBackground = bg_brush_;
    wc.lpszClassName = cls_name;
    RegisterClassExW(&wc);

    int screen_w = GetSystemMetrics(SM_CXSCREEN);
    int screen_h = GetSystemMetrics(SM_CYSCREEN);
    int win_w = (screen_w > 1520) ? 1480 : std::max(1100, screen_w - 80);
    int win_h = (screen_h > 980) ? 920 : std::max(720, screen_h - 80);
    int x = std::max(0, (screen_w - win_w) / 2);
    int y = std::max(0, (screen_h - win_h) / 2);

    std::wstring init_title = utf8_to_wide(backend_->window_title_utf8());
    hwnd_ = CreateWindowExW(
        0,
        cls_name,
        init_title.c_str(),
        WS_OVERLAPPEDWINDOW,
        x, y, win_w, win_h,
        nullptr,
        nullptr,
        hInstance_,
        this);

    if (!hwnd_) return false;

    BOOL dark_mode = TRUE;
    DwmSetWindowAttribute(hwnd_, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark_mode, sizeof(dark_mode));

    ShowWindow(hwnd_, nCmdShow);
    UpdateWindow(hwnd_);

    init_webview2();
    return true;
}

void WebViewHost::init_webview2() {
    std::wstring user_data = resolve_user_data_dir();
    HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(
        nullptr,
        user_data.c_str(),
        nullptr,
        Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
            [this](HRESULT result, ICoreWebView2Environment* env) -> HRESULT {
                if (FAILED(result) || !env || !IsWindow(hwnd_)) {
                    MessageBoxW(
                        hwnd_,
                        L"无法初始化 Microsoft Edge WebView2 运行时。\n请确认系统已安装 WebView2 Runtime。",
                        L"StoryGraph Studio — 运行时错误",
                        MB_OK | MB_ICONERROR);
                    return result;
                }

                env->CreateCoreWebView2Controller(
                    hwnd_,
                    Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                        [this](HRESULT ctrl_res, ICoreWebView2Controller* ctrl) -> HRESULT {
                            if (FAILED(ctrl_res) || !ctrl || !IsWindow(hwnd_)) {
                                return ctrl_res;
                            }
                            controller_ = ctrl;
                            controller_->get_CoreWebView2(&webview_);

                            ComPtr<ICoreWebView2Controller2> ctrl2;
                            if (SUCCEEDED(controller_.As(&ctrl2)) && ctrl2) {
                                COREWEBVIEW2_COLOR bg{255, 11, 15, 23};
                                ctrl2->put_DefaultBackgroundColor(bg);
                            }

                            ComPtr<ICoreWebView2Settings> settings;
                            if (SUCCEEDED(webview_->get_Settings(&settings)) && settings) {
                                settings->put_IsScriptEnabled(TRUE);
                                settings->put_AreDefaultScriptDialogsEnabled(TRUE);
                                settings->put_IsWebMessageEnabled(TRUE);
                                settings->put_IsStatusBarEnabled(FALSE);
                            }

                            ComPtr<ICoreWebView2_3> webview3;
                            if (SUCCEEDED(webview_.As(&webview3)) && webview3) {
                                std::wstring ui_dir = resolve_ui_dir();
                                webview3->SetVirtualHostNameToFolderMapping(
                                    L"app.storygraph.local",
                                    ui_dir.c_str(),
                                    COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_ALLOW);
                            }

                            webview_->add_WebMessageReceived(
                                Callback<ICoreWebView2WebMessageReceivedEventHandler>(
                                    [this](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
                                        LPWSTR json_w = nullptr;
                                        if (SUCCEEDED(args->get_WebMessageAsJson(&json_w)) && json_w) {
                                            std::string utf8 = wide_to_utf8(json_w);
                                            CoTaskMemFree(json_w);
                                            if (backend_) {
                                                backend_->handle_web_message(utf8);
                                            }
                                        }
                                        return S_OK;
                                    }).Get(),
                                nullptr);

                            backend_->attach_ui(
                                hwnd_,
                                [this](const std::string& json) { post_json_to_web(json); },
                                [this](std::function<void()> task) { dispatch_to_ui(std::move(task)); });

                            resize_webview();
                            webview_->Navigate(L"https://app.storygraph.local/index.html");
                            return S_OK;
                        }).Get());
                return S_OK;
            }).Get());

    if (FAILED(hr)) {
        MessageBoxW(
            hwnd_,
            L"创建 WebView2 环境失败，请检查 WebView2 Runtime 与 WebView2Loader.dll。",
            L"StoryGraph Studio — 启动错误",
            MB_OK | MB_ICONERROR);
    }
}

void WebViewHost::resize_webview() {
    if (!controller_ || !IsWindow(hwnd_)) return;
    RECT bounds{};
    GetClientRect(hwnd_, &bounds);
    controller_->put_Bounds(bounds);
}

void WebViewHost::dispatch_to_ui(std::function<void()> task) {
    if (!IsWindow(hwnd_)) return;
    {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        ui_queue_.push(std::move(task));
    }
    PostMessageW(hwnd_, WM_APP_DISPATCH, 0, 0);
}

void WebViewHost::drain_ui_queue() {
    std::vector<std::function<void()>> batch;
    {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        while (!ui_queue_.empty()) {
            batch.push_back(std::move(ui_queue_.front()));
            ui_queue_.pop();
        }
    }
    for (auto& fn : batch) {
        if (fn) fn();
    }
}

void WebViewHost::post_json_to_web(const std::string& json_utf8) {
    if (!webview_) return;
    std::wstring wide = utf8_to_wide(json_utf8);
    webview_->PostWebMessageAsJson(wide.c_str());
}

int WebViewHost::run_message_loop() {
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

LRESULT CALLBACK WebViewHost::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    WebViewHost* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<WebViewHost*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<WebViewHost*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (self) {
        switch (msg) {
            case WM_SIZE:
                self->resize_webview();
                return 0;

            case WM_SETFOCUS:
                if (self->controller_) {
                    self->controller_->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
                }
                return 0;

            case WM_GETMINMAXINFO: {
                auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
                mmi->ptMinTrackSize.x = 1080;
                mmi->ptMinTrackSize.y = 680;
                return 0;
            }

            case WM_APP_DISPATCH:
                self->drain_ui_queue();
                return 0;

            case WM_CLOSE:
                if (self->backend_ && !self->backend_->handle_close_request(hwnd)) {
                    return 0;
                }
                DestroyWindow(hwnd);
                return 0;

            case WM_DESTROY:
                if (self->backend_) self->backend_->detach_ui();
                if (self->controller_) {
                    self->controller_->Close();
                    self->controller_.Reset();
                }
                self->webview_.Reset();
                PostQuitMessage(0);
                return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace storygraph::win32

#include "webview_host.hpp"
#include "doubao_bridge_script.hpp"
#include "resource.h"
#include "storygraph/json_lite.hpp"
#include "storygraph/utf8_path.hpp"

#include <dwmapi.h>
#include <shlobj.h>

#include <algorithm>
#include <filesystem>
#include <vector>

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif

namespace storygraph::win32 {

using Microsoft::WRL::ComPtr;

// 针对各 WebView2 回调接口的显式虚函数特化，确保 vtable 严格匹配 ABI
template <typename Interface, typename Fn>
struct Wv2Handler;

template <typename Fn>
struct Wv2Handler<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler, Fn> final
    : public ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler {
    std::atomic<ULONG> ref_{1};
    Fn fn_;
    explicit Wv2Handler(Fn&& f) : fn_(std::move(f)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown) { *ppv = this; AddRef(); return S_OK; }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override { ULONG r = --ref_; if (!r) delete this; return r; }
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT res, ICoreWebView2Environment* env) override { return fn_(res, env); }
};

template <typename Fn>
struct Wv2Handler<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler, Fn> final
    : public ICoreWebView2CreateCoreWebView2ControllerCompletedHandler {
    std::atomic<ULONG> ref_{1};
    Fn fn_;
    explicit Wv2Handler(Fn&& f) : fn_(std::move(f)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown) { *ppv = this; AddRef(); return S_OK; }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override { ULONG r = --ref_; if (!r) delete this; return r; }
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT res, ICoreWebView2Controller* ctrl) override { return fn_(res, ctrl); }
};

template <typename Fn>
struct Wv2Handler<ICoreWebView2WebMessageReceivedEventHandler, Fn> final
    : public ICoreWebView2WebMessageReceivedEventHandler {
    std::atomic<ULONG> ref_{1};
    Fn fn_;
    explicit Wv2Handler(Fn&& f) : fn_(std::move(f)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown) { *ppv = this; AddRef(); return S_OK; }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override { ULONG r = --ref_; if (!r) delete this; return r; }
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2* s, ICoreWebView2WebMessageReceivedEventArgs* a) override { return fn_(s, a); }
};

template <typename Fn>
struct Wv2Handler<ICoreWebView2NewWindowRequestedEventHandler, Fn> final
    : public ICoreWebView2NewWindowRequestedEventHandler {
    std::atomic<ULONG> ref_{1};
    Fn fn_;
    explicit Wv2Handler(Fn&& f) : fn_(std::move(f)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown) { *ppv = this; AddRef(); return S_OK; }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override { ULONG r = --ref_; if (!r) delete this; return r; }
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2* s, ICoreWebView2NewWindowRequestedEventArgs* a) override { return fn_(s, a); }
};

template <typename Fn>
struct Wv2Handler<ICoreWebView2NavigationCompletedEventHandler, Fn> final
    : public ICoreWebView2NavigationCompletedEventHandler {
    std::atomic<ULONG> ref_{1};
    Fn fn_;
    explicit Wv2Handler(Fn&& f) : fn_(std::move(f)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown) { *ppv = this; AddRef(); return S_OK; }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override { ULONG r = --ref_; if (!r) delete this; return r; }
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2* s, ICoreWebView2NavigationCompletedEventArgs* a) override { return fn_(s, a); }
};

template <typename Interface, typename Fn>
ComPtr<Interface> Callback(Fn&& fn) {
    ComPtr<Interface> ptr;
    ptr.Attach(new Wv2Handler<Interface, std::decay_t<Fn>>(std::forward<Fn>(fn)));
    return ptr;
}

namespace {

int query_window_dpi(HWND hwnd) {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
        auto fn = reinterpret_cast<GetDpiForWindowFn>(GetProcAddress(user32, "GetDpiForWindow"));
        if (fn && hwnd) {
            UINT d = fn(hwnd);
            if (d >= 72 && d <= 480) return static_cast<int>(d);
        }
    }
    return 96;
}

} // namespace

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

std::wstring WebViewHost::resolve_doubao_user_data_dir() const {
    PWSTR local_app_data = nullptr;
    std::filesystem::path base;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local_app_data)) && local_app_data) {
        base = std::filesystem::path(local_app_data);
        CoTaskMemFree(local_app_data);
    } else {
        base = std::filesystem::temp_directory_path();
    }
    return (base / L"StoryGraphStudio" / L"WebView2Data_Doubao").wstring();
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
                            if (SUCCEEDED(controller_->QueryInterface(IID_ICoreWebView2Controller2, reinterpret_cast<void**>(ctrl2.GetAddressOf()))) && ctrl2) {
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
                            if (SUCCEEDED(webview_->QueryInterface(IID_ICoreWebView2_3, reinterpret_cast<void**>(webview3.GetAddressOf()))) && webview3) {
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

                            DoubaoHostActions doubao_actions;
                            doubao_actions.set_visible = [this](bool vis) { set_doubao_visible(vis); };
                            doubao_actions.set_width = [this](int px) { set_doubao_width(px); };
                            doubao_actions.navigate = [this](const std::string& url) { navigate_doubao(url); };
                            doubao_actions.reload = [this]() { reload_doubao(); };
                            doubao_actions.send_prompt = [this](const std::string& req_id, const std::string& prompt) {
                                send_prompt_to_doubao(req_id, prompt);
                            };
                            doubao_actions.cancel = [this](const std::string& req_id) { cancel_doubao(req_id); };
                            doubao_actions.capture_latest = [this]() { capture_latest_doubao(); };

                            backend_->attach_ui(
                                hwnd_,
                                [this](const std::string& json) { post_json_to_web(json); },
                                [this](std::function<void()> task) { dispatch_to_ui(std::move(task)); },
                                std::move(doubao_actions));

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

void WebViewHost::ensure_doubao_webview() {
    if (doubao_webview_ || doubao_initializing_ || !IsWindow(hwnd_)) return;
    doubao_initializing_ = true;

    std::wstring doubao_data = resolve_doubao_user_data_dir();
    HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(
        nullptr,
        doubao_data.c_str(),
        nullptr,
        Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
            [this](HRESULT result, ICoreWebView2Environment* env) -> HRESULT {
                if (FAILED(result) || !env || !IsWindow(hwnd_)) {
                    doubao_initializing_ = false;
                    if (backend_) {
                        backend_->handle_doubao_web_message(
                            "{\"type\":\"doubao_host_error\",\"error\":\"无法初始化内置豆包浏览器 WebView2 环境。\"}");
                    }
                    return result;
                }

                env->CreateCoreWebView2Controller(
                    hwnd_,
                    Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                        [this](HRESULT ctrl_res, ICoreWebView2Controller* ctrl) -> HRESULT {
                            doubao_initializing_ = false;
                            if (FAILED(ctrl_res) || !ctrl || !IsWindow(hwnd_)) {
                                return ctrl_res;
                            }
                            doubao_controller_ = ctrl;
                            doubao_controller_->get_CoreWebView2(&doubao_webview_);

                            ComPtr<ICoreWebView2Controller2> ctrl2;
                            if (SUCCEEDED(doubao_controller_->QueryInterface(IID_ICoreWebView2Controller2, reinterpret_cast<void**>(ctrl2.GetAddressOf()))) && ctrl2) {
                                COREWEBVIEW2_COLOR bg{255, 15, 23, 42};
                                ctrl2->put_DefaultBackgroundColor(bg);
                            }

                            ComPtr<ICoreWebView2Settings> settings;
                            if (SUCCEEDED(doubao_webview_->get_Settings(&settings)) && settings) {
                                settings->put_IsScriptEnabled(TRUE);
                                settings->put_AreDefaultScriptDialogsEnabled(TRUE);
                                settings->put_IsWebMessageEnabled(TRUE);
                                settings->put_IsStatusBarEnabled(FALSE);
                            }

                            std::wstring init_js = utf8_to_wide(kDoubaoBridgeInitScript);
                            doubao_webview_->AddScriptToExecuteOnDocumentCreated(init_js.c_str(), nullptr);

                            doubao_webview_->add_WebMessageReceived(
                                Callback<ICoreWebView2WebMessageReceivedEventHandler>(
                                    [this](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
                                        LPWSTR json_w = nullptr;
                                        if (SUCCEEDED(args->get_WebMessageAsJson(&json_w)) && json_w) {
                                            std::string utf8 = wide_to_utf8(json_w);
                                            CoTaskMemFree(json_w);
                                            if (backend_) {
                                                backend_->handle_doubao_web_message(utf8);
                                            }
                                        }
                                        return S_OK;
                                    }).Get(),
                                nullptr);

                            // 在同一内置浏览器框内打开豆包站内新窗口链接，避免弹出外部浏览器打断协作
                            doubao_webview_->add_NewWindowRequested(
                                Callback<ICoreWebView2NewWindowRequestedEventHandler>(
                                    [this](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT {
                                        LPWSTR uri_w = nullptr;
                                        if (SUCCEEDED(args->get_Uri(&uri_w)) && uri_w) {
                                            std::string uri = wide_to_utf8(uri_w);
                                            CoTaskMemFree(uri_w);
                                            if (uri.find("doubao.com") != std::string::npos && doubao_webview_) {
                                                args->put_Handled(TRUE);
                                                doubao_webview_->Navigate(utf8_to_wide(uri).c_str());
                                            }
                                        }
                                        return S_OK;
                                    }).Get(),
                                nullptr);

                            doubao_webview_->add_NavigationCompleted(
                                Callback<ICoreWebView2NavigationCompletedEventHandler>(
                                    [this](ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs*) -> HRESULT {
                                        exec_doubao_script(kDoubaoBridgeInitScript);
                                        if (!pending_doubao_req_id_.empty()) {
                                            std::string rid = std::move(pending_doubao_req_id_);
                                            std::string pr = std::move(pending_doubao_prompt_);
                                            pending_doubao_req_id_.clear();
                                            pending_doubao_prompt_.clear();
                                            send_prompt_to_doubao(rid, pr);
                                        }
                                        return S_OK;
                                    }).Get(),
                                nullptr);

                            doubao_ready_init_ = true;
                            resize_webview();
                            doubao_webview_->Navigate(L"https://www.doubao.com/chat/");
                            return S_OK;
                        }).Get());
                return S_OK;
            }).Get());

    if (FAILED(hr)) {
        doubao_initializing_ = false;
    }
}

void WebViewHost::resize_webview() {
    if (!IsWindow(hwnd_)) return;
    RECT bounds{};
    GetClientRect(hwnd_, &bounds);
    int client_w = bounds.right - bounds.left;
    int client_h = bounds.bottom - bounds.top;

    if (doubao_visible_ && doubao_controller_) {
        int dpi = query_window_dpi(hwnd_);
        int desired_px = MulDiv(doubao_width_logical_, dpi, 96);
        int min_main_px = std::min(620, std::max(360, client_w / 2));
        int max_doubao_px = std::max(280, client_w - min_main_px);
        int doubao_px = std::clamp(desired_px, 280, max_doubao_px);

        RECT main_rect{0, 0, std::max(0, client_w - doubao_px), client_h};
        RECT doubao_rect{std::max(0, client_w - doubao_px), 0, client_w, client_h};

        if (controller_) controller_->put_Bounds(main_rect);
        doubao_controller_->put_Bounds(doubao_rect);
        doubao_controller_->put_IsVisible(TRUE);
    } else {
        if (controller_) controller_->put_Bounds(bounds);
        if (doubao_controller_) doubao_controller_->put_IsVisible(FALSE);
    }
}

void WebViewHost::set_doubao_visible(bool visible) {
    doubao_visible_ = visible;
    if (visible) {
        ensure_doubao_webview();
    }
    resize_webview();
}

void WebViewHost::set_doubao_width(int logical_px) {
    doubao_width_logical_ = std::clamp(logical_px, 340, 760);
    resize_webview();
}

void WebViewHost::navigate_doubao(const std::string& url_utf8) {
    ensure_doubao_webview();
    if (doubao_webview_ && !url_utf8.empty()) {
        doubao_webview_->Navigate(utf8_to_wide(url_utf8).c_str());
    }
}

void WebViewHost::reload_doubao() {
    ensure_doubao_webview();
    if (doubao_webview_) {
        doubao_webview_->Reload();
    }
}

void WebViewHost::exec_doubao_script(const std::string& js_utf8) {
    if (!doubao_webview_ || js_utf8.empty()) return;
    std::wstring wide = utf8_to_wide(js_utf8);
    doubao_webview_->ExecuteScript(wide.c_str(), nullptr);
}

void WebViewHost::send_prompt_to_doubao(const std::string& req_id, const std::string& prompt_utf8) {
    if (!doubao_visible_) {
        doubao_visible_ = true;
    }
    if (!doubao_webview_) {
        pending_doubao_req_id_ = req_id;
        pending_doubao_prompt_ = prompt_utf8;
        ensure_doubao_webview();
        resize_webview();
        return;
    }
    resize_webview();
    std::string req_json = JsonValue(req_id).dump();
    std::string prompt_json = JsonValue(prompt_utf8).dump();
    std::string js =
        "(() => { if (!window.__sgDoubao) { " + std::string(kDoubaoBridgeInitScript) + " } "
        "if (window.__sgDoubao) window.__sgDoubao.sendPrompt(" + req_json + ", " + prompt_json + "); })();";
    exec_doubao_script(js);
}

void WebViewHost::cancel_doubao(const std::string& req_id) {
    pending_doubao_req_id_.clear();
    pending_doubao_prompt_.clear();
    if (!doubao_webview_) return;
    std::string req_json = JsonValue(req_id).dump();
    exec_doubao_script("if (window.__sgDoubao) window.__sgDoubao.cancel(" + req_json + ");");
}

void WebViewHost::capture_latest_doubao() {
    if (!doubao_webview_) {
        set_doubao_visible(true);
        return;
    }
    exec_doubao_script("if (window.__sgDoubao) window.__sgDoubao.captureLatest();");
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
                if (self->controller_ && !self->doubao_visible_) {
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
                if (self->doubao_controller_) {
                    self->doubao_controller_->Close();
                    self->doubao_controller_.Reset();
                }
                self->doubao_webview_.Reset();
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

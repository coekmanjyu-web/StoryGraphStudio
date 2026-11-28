#pragma once

#include "app_backend.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wrl.h>
#include <WebView2.h>

#include <functional>
#include <memory>
#include <mutex>
#include <queue>
#include <string>

namespace storygraph::win32 {

class WebViewHost {
public:
    WebViewHost(HINSTANCE hInstance, std::shared_ptr<AppBackend> backend);
    ~WebViewHost();

    bool create_and_show(int nCmdShow);
    int run_message_loop();

private:
    static constexpr UINT WM_APP_DISPATCH = WM_APP + 1;

    HINSTANCE hInstance_ = nullptr;
    HWND hwnd_ = nullptr;
    HBRUSH bg_brush_ = nullptr;
    std::shared_ptr<AppBackend> backend_;

    Microsoft::WRL::ComPtr<ICoreWebView2Controller> controller_;
    Microsoft::WRL::ComPtr<ICoreWebView2> webview_;

    std::mutex queue_mutex_;
    std::queue<std::function<void()>> ui_queue_;

    void init_webview2();
    void resize_webview();
    void dispatch_to_ui(std::function<void()> task);
    void drain_ui_queue();
    void post_json_to_web(const std::string& json_utf8);

    std::wstring resolve_ui_dir() const;
    std::wstring resolve_user_data_dir() const;

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
};

} // namespace storygraph::win32

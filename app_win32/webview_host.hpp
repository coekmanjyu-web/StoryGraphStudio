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

    // 主界面 WebView2
    Microsoft::WRL::ComPtr<ICoreWebView2Controller> controller_;
    Microsoft::WRL::ComPtr<ICoreWebView2> webview_;

    // 内置可见豆包网页版 WebView2（右侧停靠分栏，独立持久化 Cookie/登录态）
    Microsoft::WRL::ComPtr<ICoreWebView2Controller> doubao_controller_;
    Microsoft::WRL::ComPtr<ICoreWebView2> doubao_webview_;
    bool doubao_initializing_ = false;
    bool doubao_ready_init_ = false;
    bool doubao_visible_ = false;
    int doubao_width_logical_ = 460;
    std::string pending_doubao_req_id_;
    std::string pending_doubao_prompt_;

    std::mutex queue_mutex_;
    std::queue<std::function<void()>> ui_queue_;

    void init_webview2();
    void ensure_doubao_webview();
    void resize_webview();
    void dispatch_to_ui(std::function<void()> task);
    void drain_ui_queue();
    void post_json_to_web(const std::string& json_utf8);

    // 豆包内置浏览器控制接口（始终在 UI 线程执行）
    void set_doubao_visible(bool visible);
    void set_doubao_width(int logical_px);
    void navigate_doubao(const std::string& url_utf8);
    void reload_doubao();
    void send_prompt_to_doubao(const std::string& req_id, const std::string& prompt_utf8);
    void cancel_doubao(const std::string& req_id);
    void capture_latest_doubao();
    void exec_doubao_script(const std::string& js_utf8);

    std::wstring resolve_ui_dir() const;
    std::wstring resolve_user_data_dir() const;
    std::wstring resolve_doubao_user_data_dir() const;

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
};

} // namespace storygraph::win32

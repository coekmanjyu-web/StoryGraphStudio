#include "app_backend.hpp"
#include "webview_host.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>

#include <cstdio>
#include <cstring>
#include <memory>

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR lpCmdLine, int nCmdShow) {
    if (lpCmdLine && wcsstr(lpCmdLine, L"--self-test") != nullptr) {
        HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
        if (hOut == nullptr || hOut == INVALID_HANDLE_VALUE || GetFileType(hOut) == FILE_TYPE_UNKNOWN) {
            if (AttachConsole(ATTACH_PARENT_PROCESS)) {
                FILE* fp = nullptr;
                freopen_s(&fp, "CONOUT$", "w", stdout);
                freopen_s(&fp, "CONOUT$", "w", stderr);
            }
        }
        SetConsoleOutputCP(CP_UTF8);
        bool ok = storygraph::win32::AppBackend::run_self_test();
        return ok ? 0 : 1;
    }

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    HRESULT hr_com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(hr_com)) {
        MessageBoxW(nullptr, L"COM 初始化失败。", L"StoryGraph Studio", MB_OK | MB_ICONERROR);
        return -1;
    }

    {
        auto backend = std::make_shared<storygraph::win32::AppBackend>();
        storygraph::win32::WebViewHost host(hInstance, backend);
        if (!host.create_and_show(nCmdShow)) {
            CoUninitialize();
            return -1;
        }
        int code = host.run_message_loop();
        CoUninitialize();
        return code;
    }
}

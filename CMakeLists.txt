cmake_minimum_required(VERSION 3.21)
project(StoryGraphStudio VERSION 0.2.6 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# 必须在所有 target 之前设置 /utf-8 与静态/动态 CRT 策略（注意：必须在 project() 之后，MSVC 变量才生效）
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:DebugDLL>")
    add_compile_options(/utf-8 /W3)
    add_definitions(-DNOMINMAX -DUNICODE -D_UNICODE)
endif()

# 1. 零依赖 C++20 核心引擎库
add_library(storygraph_core STATIC
    core/src/project_store.cpp
    core/src/context_compiler.cpp
    core/src/exporter.cpp
    core/src/git_manager.cpp
)
target_include_directories(storygraph_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/core/include)

# 2. C++20 核心单元测试
enable_testing()
add_executable(test_storygraph_core tests/test_core.cpp)
target_link_libraries(test_storygraph_core PRIVATE storygraph_core)
add_test(NAME StoryGraphCoreTests COMMAND test_storygraph_core)

# 3. 桌面端主程序与单文件安装包
if(WIN32)
    set(WEBVIEW2_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/third_party/webview2")
    add_executable(StoryGraphStudio WIN32
        app_win32/win_main.cpp
        app_win32/doubao_bridge_script.hpp
        app_win32/webview_host.hpp
        app_win32/webview_host.cpp
        app_win32/secret_store.hpp
        app_win32/secret_store.cpp
        app_win32/app_backend.hpp
        app_win32/app_backend.cpp
        app_win32/app_backend_config.cpp
        app_win32/app_backend_graph.cpp
        app_win32/app_backend_ai.cpp
        app_win32/ai_client.hpp
        app_win32/ai_client.cpp
        app_win32/oauth_client.hpp
        app_win32/oauth_client.cpp
        app_win32/usage_tracker.hpp
        app_win32/usage_tracker.cpp
        app_win32/resource.h
        app_win32/app.rc
    )
    target_include_directories(StoryGraphStudio PRIVATE "${WEBVIEW2_ROOT}/include")
    target_link_libraries(StoryGraphStudio PRIVATE
        storygraph_core
        "${WEBVIEW2_ROOT}/x64/WebView2Loader.dll.lib"
        winhttp
        ws2_32
        bcrypt
        crypt32
        dwmapi
        shell32
        ole32
        uuid
        shlwapi
    )

    add_custom_command(TARGET StoryGraphStudio POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${WEBVIEW2_ROOT}/x64/WebView2Loader.dll"
            "$<TARGET_FILE_DIR:StoryGraphStudio>/WebView2Loader.dll"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/README.md"
            "$<TARGET_FILE_DIR:StoryGraphStudio>/README.md"
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/app_win32/ui"
            "$<TARGET_FILE_DIR:StoryGraphStudio>/ui"
        COMMENT "Copying WebView2Loader.dll, README.md and UI assets"
    )

    add_custom_target(sync_ui ALL
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/app_win32/ui"
            "$<TARGET_FILE_DIR:StoryGraphStudio>/ui"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/README.md"
            "$<TARGET_FILE_DIR:StoryGraphStudio>/README.md"
        DEPENDS StoryGraphStudio
        COMMENT "Syncing StoryGraph Studio UI assets"
    )

    add_test(NAME StoryGraphWin32SelfTest COMMAND StoryGraphStudio --self-test)

    # 4. 构建期 LZMS 压缩打包器
    add_executable(sg_pack
        installer/pack_payload.cpp
        installer/payload_format.hpp
    )
    target_link_libraries(sg_pack PRIVATE storygraph_core cabinet)

    # 5. 单文件开箱即用安装/卸载程序 (StoryGraphStudio_Setup_v0.2.5_x64.exe)
    set(INSTALLER_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/installer_gen")
    file(MAKE_DIRECTORY "${INSTALLER_GEN_DIR}")
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/installer/setup.rc.in" "${INSTALLER_GEN_DIR}/setup.rc" COPYONLY)
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/installer/setup_resource.h" "${INSTALLER_GEN_DIR}/setup_resource.h" COPYONLY)
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/assets/StoryGraphStudio.ico" "${INSTALLER_GEN_DIR}/StoryGraphStudio.ico" COPYONLY)

    add_custom_command(
        OUTPUT "${INSTALLER_GEN_DIR}/payload.sgpak"
        COMMAND $<TARGET_FILE:sg_pack>
            "${INSTALLER_GEN_DIR}/payload.sgpak"
            "$<TARGET_FILE_DIR:StoryGraphStudio>"
            "StoryGraphStudio.exe"
            "WebView2Loader.dll"
            "ui/index.html"
            "ui/styles.css"
            "ui/app.js"
            "ui/js/state.js"
            "ui/js/canvas.js"
            "ui/js/worlds.js"
            "ui/js/editor.js"
            "ui/js/chat_ai.js"
            "ui/js/search_git.js"
            "ui/js/writer.js"
            "ui/js/settings.js"
            "README.md"
        DEPENDS
            sg_pack
            StoryGraphStudio
            sync_ui
            "${CMAKE_CURRENT_SOURCE_DIR}/app_win32/ui/index.html"
            "${CMAKE_CURRENT_SOURCE_DIR}/app_win32/ui/styles.css"
            "${CMAKE_CURRENT_SOURCE_DIR}/app_win32/ui/app.js"
            "${CMAKE_CURRENT_SOURCE_DIR}/app_win32/ui/js/state.js"
            "${CMAKE_CURRENT_SOURCE_DIR}/app_win32/ui/js/canvas.js"
            "${CMAKE_CURRENT_SOURCE_DIR}/app_win32/ui/js/worlds.js"
            "${CMAKE_CURRENT_SOURCE_DIR}/app_win32/ui/js/editor.js"
            "${CMAKE_CURRENT_SOURCE_DIR}/app_win32/ui/js/chat_ai.js"
            "${CMAKE_CURRENT_SOURCE_DIR}/app_win32/ui/js/search_git.js"
            "${CMAKE_CURRENT_SOURCE_DIR}/app_win32/ui/js/writer.js"
            "${CMAKE_CURRENT_SOURCE_DIR}/app_win32/ui/js/settings.js"
            "${CMAKE_CURRENT_SOURCE_DIR}/README.md"
        COMMENT "Compressing StoryGraph Studio payload (LZMS)"
    )

    add_custom_target(generate_setup_payload DEPENDS "${INSTALLER_GEN_DIR}/payload.sgpak")

    set_source_files_properties("${INSTALLER_GEN_DIR}/setup.rc" PROPERTIES
        OBJECT_DEPENDS "${INSTALLER_GEN_DIR}/payload.sgpak;${INSTALLER_GEN_DIR}/StoryGraphStudio.ico;${INSTALLER_GEN_DIR}/setup_resource.h"
    )

    add_executable(StoryGraphStudio_Setup WIN32
        installer/setup_main.cpp
        installer/payload_format.hpp
        "${INSTALLER_GEN_DIR}/setup.rc"
    )
    target_include_directories(StoryGraphStudio_Setup PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/core/include"
        "${INSTALLER_GEN_DIR}"
    )
    target_link_libraries(StoryGraphStudio_Setup PRIVATE
        storygraph_core
        cabinet
        shell32
        ole32
        uuid
        shlwapi
        dwmapi
        comctl32
        advapi32
        msimg32
        gdi32
        user32
    )
    add_dependencies(StoryGraphStudio_Setup generate_setup_payload)
    set_target_properties(StoryGraphStudio_Setup PROPERTIES
        OUTPUT_NAME "StoryGraphStudio_Setup_v0.2.6_x64"
    )
endif()

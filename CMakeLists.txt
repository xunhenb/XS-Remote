cmake_minimum_required(VERSION 3.25)

# XS Remote：Windows 10/11 x64 远程协助工程。
# 说明：阶段 1 只构建公共基础库、ImGui/DX11 客户端骨架与 asio 服务端监听器。
project(XSRemote VERSION 1.1.0 LANGUAGES CXX)

if(NOT WIN32)
    message(FATAL_ERROR "XS Remote 仅支持 Windows。")
endif()

if(NOT MSVC)
    message(FATAL_ERROR "本工程固定使用 MSVC v143（Visual Studio 2022）构建。")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# 多配置生成器下把两个 exe 放到同一个 bin/<Config> 目录，方便运行与排错。
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

option(RA_BUILD_CLIENT "Build XS Remote 客户端.exe" ON)
option(RA_BUILD_SERVER "Build XS Remote Server.exe" ON)

find_package(spdlog CONFIG REQUIRED)
find_package(fmt CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(asio CONFIG REQUIRED)
find_package(kcp CONFIG REQUIRED)

# 公共编译选项集中在一个 INTERFACE target 中，避免污染第三方静态库。
add_library(ra_project_options INTERFACE)
target_compile_definitions(ra_project_options INTERFACE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    _WIN32_WINNT=0x0A00
    ASIO_STANDALONE
)
target_compile_options(ra_project_options INTERFACE
    $<$<CXX_COMPILER_ID:MSVC>:/utf-8>
    $<$<CXX_COMPILER_ID:MSVC>:/W4>
    $<$<CXX_COMPILER_ID:MSVC>:/permissive->
    $<$<CXX_COMPILER_ID:MSVC>:/Zc:__cplusplus>
    $<$<CXX_COMPILER_ID:MSVC>:/EHsc>
)

# 把 vcpkg 的动态运行时 DLL 复制到 exe 旁边；没有 DLL 时脚本会安全地什么都不做。
function(ra_copy_runtime_dlls target)
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND "${CMAKE_COMMAND}"
            "-DDESTINATION=$<TARGET_FILE_DIR:${target}>"
            "-DDLLS=$<JOIN:$<TARGET_RUNTIME_DLLS:${target}>,|>"
            -P "${CMAKE_SOURCE_DIR}/cmake/CopyRuntimeDlls.cmake"
        COMMENT "Copying runtime DLLs for ${target}"
        VERBATIM
    )
endfunction()

# ---------------------------------------------------------------------------
# common：协议、Result、日志、路径
# ---------------------------------------------------------------------------
add_library(ra_common STATIC)
add_library(XSRemote::common ALIAS ra_common)

target_sources(ra_common
    PRIVATE
        common/src/Config.cpp
        common/src/Crypto.cpp
        common/src/Logging.cpp
        common/src/MediaProtocol.cpp
        common/src/Paths.cpp
        common/src/Platform.cpp
        common/src/Protocol.cpp
        common/src/Text.cpp
        common/src/UdpSocket.cpp
        common/src/TlsProxy.cpp
    PUBLIC
        common/include/ra/common/ComPtr.h
        common/include/ra/common/Config.h
        common/include/ra/common/Crypto.h
        common/include/ra/common/Logging.h
        common/include/ra/common/MediaProtocol.h
        common/include/ra/common/Models.h
        common/include/ra/common/Paths.h
        common/include/ra/common/Platform.h
        common/include/ra/common/Protocol.h
        common/include/ra/common/Result.h
        common/include/ra/common/UdpSocket.h
        common/include/ra/common/Text.h
        common/include/ra/common/TlsProxy.h
)

target_include_directories(ra_common
    PUBLIC
        "${CMAKE_SOURCE_DIR}/common/include"
)

target_link_libraries(ra_common
    PUBLIC
        ra_project_options
        spdlog::spdlog
        fmt::fmt
        nlohmann_json::nlohmann_json
    PRIVATE
        shell32
        ole32
        uuid
        bcrypt
        crypt32
        ws2_32
)

target_compile_features(ra_common PUBLIC cxx_std_20)
set_target_properties(ra_common PROPERTIES FOLDER "common")

# ---------------------------------------------------------------------------
# client：Win32 + DX11 + Dear ImGui
# ---------------------------------------------------------------------------
if(RA_BUILD_CLIENT)
    find_package(imgui CONFIG REQUIRED)

    add_executable(ra_client WIN32)
    set_target_properties(ra_client PROPERTIES
        OUTPUT_NAME "XS Remote"
        FOLDER "client"
    )

    target_sources(ra_client
        PRIVATE
            client/src/main.cpp
            client/src/ClientApp.cpp
            client/src/Dx11Context.cpp
            client/src/Win32Window.cpp
            client/src/NetworkClient.cpp
            client/src/session/RemoteSession.cpp
            client/src/VideoTexture.cpp
            client/src/ui/BackgroundRenderer.cpp
            client/src/ui/ClientScreens.cpp
            client/src/ui/UiKit.cpp
            client/src/ui/UiTheme.cpp
            client/src/capture/DesktopDuplicator.cpp
            client/src/codec/JpegCodec.cpp
            client/src/codec/H264Codec.cpp
            client/src/codec/OpenH264Encoder.cpp
            client/src/codec/VideoEncoderFactory.cpp
            client/src/input/InputCodec.cpp
            client/src/input/InputInjector.cpp
            client/src/net/KcpChannel.cpp
            client/src/files/FileTransferService.cpp
        PUBLIC
            client/include/ra/client/ClientApp.h
            client/include/ra/client/Dx11Context.h
            client/include/ra/client/Win32Window.h
            client/include/ra/client/NetworkClient.h
            client/src/session/RemoteSession.h
            client/src/VideoTexture.h
            client/src/ui/BackgroundRenderer.h
            client/src/ui/UiKit.h
            client/src/ui/UiTheme.h
            client/src/capture/DesktopDuplicator.h
            client/src/codec/IVideoEncoder.h
            client/src/codec/JpegCodec.h
            client/src/codec/H264Codec.h
            client/src/codec/OpenH264Encoder.h
            client/src/codec/VideoEncoderFactory.h
            client/src/input/InputCodec.h
            client/src/input/InputInjector.h
            client/src/net/KcpChannel.h
            client/src/files/FileTransferService.h
    )

    target_include_directories(ra_client PRIVATE
        "${CMAKE_SOURCE_DIR}/client/include"
        "${CMAKE_SOURCE_DIR}/client/src"
        "${CMAKE_SOURCE_DIR}/third_party/openh264/api"
    )

    target_link_libraries(ra_client PRIVATE
        ra_common
        imgui::imgui
        kcp::kcp
        mfplat
        mfuuid
        d3d11
        dxgi
        dwmapi
        gdi32
        user32
        windowscodecs
        comdlg32
        d3dcompiler
        shell32
        ole32
        ws2_32
        bcrypt
        crypt32
        advapi32
    )

    target_compile_definitions(ra_client PRIVATE
        RA_VERSION="${PROJECT_VERSION}"
        RA_CLIENT_VERSION="${PROJECT_VERSION}"
    )

    # 显式把 PerMonitorV2 / longPathAware 清单合并进 exe，避免不同 CMake/VS
    # 生成器把 .manifest 仅当作普通工程文件而漏嵌入。
    target_link_options(ra_client PRIVATE
        "/MANIFEST:EMBED"
        "/MANIFESTINPUT:${CMAKE_SOURCE_DIR}/client/resources/app.manifest"
    )

    set_target_properties(ra_client PROPERTIES
        VS_DEBUGGER_WORKING_DIRECTORY "$<TARGET_FILE_DIR:ra_client>"
    )

    ra_copy_runtime_dlls(ra_client)

    # OpenH264 动态库必须和 exe 同目录，运行时装不上就退回硬件编码。
    add_custom_command(TARGET ra_client POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${CMAKE_SOURCE_DIR}/third_party/openh264/openh264-2.5.0-win64.dll"
            "$<TARGET_FILE_DIR:ra_client>"
        COMMENT "Copying OpenH264 runtime DLL"
    )
endif()

# ---------------------------------------------------------------------------
# server：asio 异步 TCP 监听
# ---------------------------------------------------------------------------
if(RA_BUILD_SERVER)
    # 控制台子系统：双击会打开命令行窗口，可直接敲管理命令；
    # 服务/无人值守用 --no-console 脱离控制台，改走网页控制台。
    add_executable(ra_server)
    set_target_properties(ra_server PROPERTIES
        OUTPUT_NAME "XS Remote Server"
        FOLDER "server"
    )

    target_sources(ra_server
        PRIVATE
            server/src/main.cpp
            server/src/ServerApp.cpp
            server/src/Connection.cpp
            server/src/ServerOptions.cpp
            server/src/AccountStore.cpp
            server/src/RelayServer.cpp
            server/src/AdminHttpServer.cpp
        PUBLIC
            server/include/ra/server/AccountStore.h
            server/include/ra/server/Connection.h
            server/include/ra/server/RelayServer.h
            server/include/ra/server/ServerApp.h
            server/include/ra/server/ServerOptions.h
            server/include/ra/server/AdminHttpServer.h
            server/include/ra/server/AdminConsoleHtml.h
    )

    target_include_directories(ra_server PRIVATE
        "${CMAKE_SOURCE_DIR}/server/include"
    )

    target_link_libraries(ra_server PRIVATE
        ra_common
        asio::asio
        ws2_32
        mswsock
        shell32
        ole32
        user32
    )

    target_compile_definitions(ra_server PRIVATE
        RA_VERSION="${PROJECT_VERSION}"
        RA_SERVER_VERSION="${PROJECT_VERSION}"
    )

    set_target_properties(ra_server PROPERTIES
        VS_DEBUGGER_WORKING_DIRECTORY "$<TARGET_FILE_DIR:ra_server>"
    )

    ra_copy_runtime_dlls(ra_server)
endif()

# 生成 VS 解决方案时，把源码/头文件按逻辑目录分组。
source_group(TREE "${CMAKE_SOURCE_DIR}/common" PREFIX "common" FILES
    common/include/ra/common/Logging.h
    common/include/ra/common/Paths.h
    common/include/ra/common/Protocol.h
    common/include/ra/common/Result.h
    common/include/ra/common/Text.h
    common/src/Logging.cpp
    common/src/Paths.cpp
    common/src/Protocol.cpp
    common/src/Text.cpp
)

message(STATUS "XS Remote ${PROJECT_VERSION}: client=${RA_BUILD_CLIENT} server=${RA_BUILD_SERVER}")

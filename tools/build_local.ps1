#requires -Version 5.1
[CmdletBinding()]
param(
    [string]$DepsRoot = "D:\dsh\AITOSX\.deps",
    [string]$OutputRoot = "D:\dsh\AITOSX\.build\local",
    [switch]$ClientOnly,
    [switch]$ServerOnly
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
$zig = (py -3 -c "import ziglang,os; print(os.path.join(os.path.dirname(ziglang.__file__),'zig.exe'))").Trim()
if (-not (Test-Path $zig)) {
    throw "zig not found; install with: py -3 -m pip install ziglang"
}

$imgui = Get-ChildItem (Join-Path $DepsRoot 'imgui') -Directory | Select-Object -First 1 -ExpandProperty FullName
$spdlog = Get-ChildItem (Join-Path $DepsRoot 'spdlog') -Directory | Select-Object -First 1 -ExpandProperty FullName
$asio = Get-ChildItem (Join-Path $DepsRoot 'asio') -Directory | Select-Object -First 1 -ExpandProperty FullName
$jsonRoot = Join-Path $DepsRoot 'include'

$commonSources = @(
    'common/src/Config.cpp', 'common/src/Crypto.cpp', 'common/src/Logging.cpp',
    'common/src/MediaProtocol.cpp', 'common/src/Paths.cpp', 'common/src/Platform.cpp', 'common/src/Protocol.cpp',
    'common/src/Text.cpp', 'common/src/UdpSocket.cpp', 'common/src/TlsProxy.cpp'
) | ForEach-Object { Join-Path $root $_ }

$defines = @(
    '-DASIO_STANDALONE', '-DNOMINMAX', '-DWIN32_LEAN_AND_MEAN',
    '-DUNICODE', '-D_UNICODE'
)
$includes = @(
    '-I', (Join-Path $root 'common/include'),
    '-I', (Join-Path $spdlog 'include'),
    '-I', (Join-Path $asio 'include'),
    '-I', $jsonRoot
)

New-Item -ItemType Directory -Force $OutputRoot | Out-Null

function Build-Client {
    $sources = @(
        'client/src/main.cpp', 'client/src/ClientApp.cpp', 'client/src/Dx11Context.cpp',
        'client/src/Win32Window.cpp', 'client/src/NetworkClient.cpp',
        'client/src/session/RemoteSession.cpp',
        'client/src/VideoTexture.cpp', 'client/src/ui/BackgroundRenderer.cpp',
        'client/src/ui/UiTheme.cpp', 'client/src/ui/UiKit.cpp',
        'client/src/ui/ClientScreens.cpp', 'client/src/capture/DesktopDuplicator.cpp',
        'client/src/codec/JpegCodec.cpp', 'client/src/codec/H264Codec.cpp', 'client/src/codec/OpenH264Encoder.cpp', 'client/src/codec/VideoEncoderFactory.cpp', 'client/src/input/InputCodec.cpp',
        'client/src/input/InputInjector.cpp', 'client/src/net/KcpChannel.cpp',
        'client/src/files/FileTransferService.cpp'
    ) | ForEach-Object { Join-Path $root $_ }
    $imguiSources = @(
        (Join-Path $imgui 'imgui.cpp'),
        (Join-Path $imgui 'imgui_draw.cpp'),
        (Join-Path $imgui 'imgui_tables.cpp'),
        (Join-Path $imgui 'imgui_widgets.cpp'),
        (Join-Path $imgui 'backends/imgui_impl_win32.cpp'),
        (Join-Path $imgui 'backends/imgui_impl_dx11.cpp')
    )
    $kcpRoot = Get-ChildItem (Join-Path $DepsRoot 'kcp') -Directory | Select-Object -First 1 -ExpandProperty FullName
    $kcpObject = Join-Path $OutputRoot 'ikcp.o'
    & $zig cc -target x86_64-windows-gnu -O2 -c (Join-Path $kcpRoot 'ikcp.c') -o $kcpObject
    if ($LASTEXITCODE -ne 0) { throw 'kcp build failed' }

    $arguments = @('c++', '-target', 'x86_64-windows-gnu', '-std=c++20', '-O1',
        '-Wl,--subsystem,windows') + $defines + $includes + @(
        '-I', (Join-Path $root 'client/include'), '-I', (Join-Path $root 'client/src'),
        '-I', (Join-Path $root 'third_party/openh264/api'),
        '-I', $imgui, '-I', (Join-Path $imgui 'backends'), '-I', $kcpRoot) +
        $sources + $commonSources + $imguiSources + @($kcpObject,
        '-lmfplat', '-ld3d11', '-ldxgi', '-ldwmapi', '-ld3dcompiler_47', '-lgdi32', '-luser32',
        '-lole32', '-luuid', '-lshell32', '-lws2_32', '-lmswsock', '-lbcrypt',
        '-lcrypt32', '-lwindowscodecs', '-lcomdlg32', '-o', (Join-Path $OutputRoot 'XS Remote.exe'))
    & $zig @arguments
    if ($LASTEXITCODE -ne 0) { throw "client build failed: $LASTEXITCODE" }
}

function Build-Server {
    $sources = @(
        'server/src/main.cpp', 'server/src/ServerApp.cpp', 'server/src/Connection.cpp',
        'server/src/ServerOptions.cpp', 'server/src/AccountStore.cpp',
        'server/src/RelayServer.cpp', 'server/src/AdminHttpServer.cpp'
    ) | ForEach-Object { Join-Path $root $_ }
    $arguments = @('c++', '-target', 'x86_64-windows-gnu', '-std=c++20', '-O1',
        '-Wl,--subsystem,windows') +
        $defines + $includes + @('-I', (Join-Path $root 'server/include')) +
        $sources + $commonSources + @(
        '-lws2_32', '-lmswsock', '-lbcrypt', '-lcrypt32', '-ladvapi32', '-lole32', '-luuid',
        '-lshell32', '-luser32', '-o', (Join-Path $OutputRoot 'XS Remote Server.exe'))
    & $zig @arguments
    if ($LASTEXITCODE -ne 0) { throw "server build failed: $LASTEXITCODE" }
}

if (-not $ServerOnly) { Build-Client }
if (-not $ClientOnly) { Build-Server }

$openH264 = Join-Path $root 'third_party/openh264/openh264-2.5.0-win64.dll'
if (Test-Path $openH264) { Copy-Item $openH264 $OutputRoot -Force }
Get-ChildItem $OutputRoot | Select-Object Name, Length, LastWriteTime

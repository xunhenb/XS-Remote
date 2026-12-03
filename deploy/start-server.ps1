#requires -Version 5.1
[CmdletBinding()]
param(
    [string]$BindAddress = "0.0.0.0",
    [int]$Port = 8443,
    [int]$RelayPort = 8444,
    [int]$Threads = 4,
    [int]$AdminPort = 8550,
    [string]$CertFile = (Join-Path (Split-Path -Parent $PSScriptRoot) "certs\server.crt"),
    [string]$KeyFile = (Join-Path (Split-Path -Parent $PSScriptRoot) "certs\server.key"),
    [string]$ServerExe = (Join-Path (Split-Path -Parent $PSScriptRoot) "dist\XS Remote Server.exe")
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

if (-not (Test-Path $ServerExe)) { throw "找不到服务端: $ServerExe" }
if (-not (Test-Path $CertFile)) { throw "找不到证书: $CertFile" }
if (-not (Test-Path $KeyFile)) { throw "找不到私钥: $KeyFile" }

$runtimeDirectory = Split-Path -Parent $ServerExe
foreach ($dll in @("libssl-3-x64.dll", "libcrypto-3-x64.dll")) {
    if (-not (Test-Path (Join-Path $runtimeDirectory $dll))) {
        throw "缺少 OpenSSL 运行库: $(Join-Path $runtimeDirectory $dll)"
    }
}

Write-Host "网页控制台: http://127.0.0.1:$AdminPort/  （令牌见 data\admin_token.txt，服务端不显示命令行窗口）"

& $ServerExe `
    --bind $BindAddress `
    --port $Port `
    --relay-port $RelayPort `
    --tls-cert $CertFile `
    --tls-key $KeyFile `
    --threads $Threads `
    --admin-port $AdminPort

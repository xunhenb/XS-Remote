#requires -Version 5.1
# 需要以管理员身份运行
[CmdletBinding()]
param(
    [int]$TlsPort = 8443,
    [int]$RelayPort = 8444
)

$ErrorActionPreference = "Stop"
$principal = New-Object Security.Principal.WindowsPrincipal(
    [Security.Principal.WindowsIdentity]::GetCurrent())
if (-not $principal.IsInRole(
        [Security.Principal.WindowsBuiltInRole]::Administrator)) {
    throw "请以管理员身份运行此脚本"
}

if (-not (Get-NetFirewallRule -DisplayName "XS Remote TLS" -ErrorAction SilentlyContinue)) {
    New-NetFirewallRule -DisplayName "XS Remote TLS" `
        -Direction Inbound -Protocol TCP -LocalPort $TlsPort -Action Allow | Out-Null
}
if (-not (Get-NetFirewallRule -DisplayName "XS Remote UDP Relay" -ErrorAction SilentlyContinue)) {
    New-NetFirewallRule -DisplayName "XS Remote UDP Relay" `
        -Direction Inbound -Protocol UDP -LocalPort $RelayPort -Action Allow | Out-Null
}

Get-NetFirewallRule -DisplayName "XS Remote TLS", "XS Remote UDP Relay" |
    Select-Object DisplayName, Enabled, Direction, Action

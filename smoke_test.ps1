#requires -Version 5.1
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$ServerExe,

    [ValidateRange(1, 65535)]
    [int]$Port = 18443,

    [ValidateRange(1, 60)]
    [int]$TimeoutSeconds = 10
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

function Read-Exact {
    param(
        [Parameter(Mandatory = $true)]
        [System.IO.Stream]$Stream,

        [Parameter(Mandatory = $true)]
        [int]$Count
    )

    $buffer = New-Object 'byte[]' $Count
    $offset = 0
    while ($offset -lt $Count) {
        $read = $Stream.Read($buffer, $offset, $Count - $offset)
        if ($read -le 0) {
            throw "Connection closed while reading $Count bytes (got $offset)."
        }
        $offset += $read
    }
    return ,$buffer
}

$serverPath = (Resolve-Path -LiteralPath $ServerExe).Path
$server = $null
$client = $null
$stream = $null

try {
    Write-Host "Starting server: $serverPath"
    $server = Start-Process -FilePath $serverPath `
        -ArgumentList @('--bind', '127.0.0.1', '--port', "$Port", '--threads', '2') `
        -PassThru -WindowStyle Hidden

    $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
    while ([DateTime]::UtcNow -lt $deadline) {
        if ($server.HasExited) {
            throw "Server exited early with code $($server.ExitCode). Check %LOCALAPPDATA%\RemoteAssist\logs\server.log"
        }

        $candidate = [System.Net.Sockets.TcpClient]::new()
        try {
            $candidate.Connect('127.0.0.1', $Port)
            $client = $candidate
            break
        }
        catch {
            $candidate.Dispose()
            Start-Sleep -Milliseconds 200
        }
    }

    if ($null -eq $client) {
        throw "Timed out waiting for 127.0.0.1:$Port."
    }

    $client.NoDelay = $true
    # 除了连接阶段，读响应阶段也必须受超时约束，否则服务端只接受不回应会永久挂起。
    $client.ReceiveTimeout = $TimeoutSeconds * 1000
    $client.SendTimeout = $TimeoutSeconds * 1000
    $stream = $client.GetStream()
    $stream.ReadTimeout = $TimeoutSeconds * 1000
    $stream.WriteTimeout = $TimeoutSeconds * 1000

    $payload = [System.Text.Encoding]::UTF8.GetBytes('{"nonce":"stage1-smoke"}')
    $header = New-Object 'byte[]' 10
    $header[0] = 0x52  # R
    $header[1] = 0x41  # A
    $header[2] = 0x53  # S
    $header[3] = 0x31  # 1
    $header[4] = 0x00
    $header[5] = 0x11  # Ping = 17
    $header[6] = [byte](($payload.Length -shr 24) -band 0xFF)
    $header[7] = [byte](($payload.Length -shr 16) -band 0xFF)
    $header[8] = [byte](($payload.Length -shr 8) -band 0xFF)
    $header[9] = [byte]($payload.Length -band 0xFF)

    $stream.Write($header, 0, $header.Length)
    $stream.Write($payload, 0, $payload.Length)
    $stream.Flush()

    $responseHeader = Read-Exact -Stream $stream -Count 10
    $magic = ([uint32]$responseHeader[0] -shl 24) -bor
             ([uint32]$responseHeader[1] -shl 16) -bor
             ([uint32]$responseHeader[2] -shl 8) -bor
             [uint32]$responseHeader[3]
    $type = ([int]$responseHeader[4] -shl 8) -bor [int]$responseHeader[5]
    $length = ([int]$responseHeader[6] -shl 24) -bor
              ([int]$responseHeader[7] -shl 16) -bor
              ([int]$responseHeader[8] -shl 8) -bor
              [int]$responseHeader[9]

    if ($magic -ne 0x52415331) {
        throw ("Bad response magic: 0x{0:X8}" -f $magic)
    }
    if ($type -ne 18) {
        throw "Expected Pong (18), got type $type."
    }
    if ($length -le 0 -or $length -gt 1048576) {
        throw "Invalid Pong payload length: $length."
    }

    $body = Read-Exact -Stream $stream -Count $length
    $jsonText = [System.Text.Encoding]::UTF8.GetString($body)
    $json = $jsonText | ConvertFrom-Json

    if ($json.nonce -ne 'stage1-smoke') {
        throw "Pong nonce mismatch. Body: $jsonText"
    }
    if ($null -eq $json.serverTimeMs) {
        throw "Pong is missing serverTimeMs. Body: $jsonText"
    }

    Write-Host "Pong: $jsonText"
    Write-Host "PASS: signaling header + Ping/Pong verified on 127.0.0.1:$Port"
}
finally {
    if ($null -ne $stream) {
        $stream.Dispose()
    }
    if ($null -ne $client) {
        $client.Dispose()
    }
    if ($null -ne $server -and -not $server.HasExited) {
        Stop-Process -Id $server.Id -Force
        $server.WaitForExit()
    }
}

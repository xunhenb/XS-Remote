#requires -Version 5.1
[CmdletBinding()]
param(
    [string]$DnsName = "localhost",
    [string]$OutputDirectory = (Join-Path (Split-Path -Parent $PSScriptRoot) "certs")
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

New-Item -ItemType Directory -Force $OutputDirectory | Out-Null

$certificate = New-SelfSignedCertificate `
    -Subject "CN=$DnsName" `
    -DnsName $DnsName, "xs-remote.local" `
    -CertStoreLocation "Cert:\CurrentUser\My" `
    -KeyAlgorithm RSA `
    -KeyLength 2048 `
    -KeyExportPolicy Exportable `
    -NotAfter (Get-Date).AddYears(3) `
    -Type Custom `
    -KeyUsage CertSign, DigitalSignature, KeyEncipherment `
    -TextExtension @(
        "2.5.29.19={critical}{text}ca=1&pathlength=1",
        "2.5.29.37={text}1.3.6.1.5.5.7.3.1"
    )

try {
    $der = $certificate.Export(
        [System.Security.Cryptography.X509Certificates.X509ContentType]::Cert)
    [System.IO.File]::WriteAllBytes(
        (Join-Path $OutputDirectory "server.crt.der"), $der)

    $certificateBase64 = [Convert]::ToBase64String(
        $der, [Base64FormattingOptions]::InsertLineBreaks)
    "-----BEGIN CERTIFICATE-----`n$certificateBase64`n-----END CERTIFICATE-----" |
        Set-Content (Join-Path $OutputDirectory "server.crt") -Encoding ascii

    $rsa = [System.Security.Cryptography.X509Certificates.RSACertificateExtensions]::GetRSAPrivateKey($certificate)
    $pkcs8 = $rsa.Key.Export(
        [System.Security.Cryptography.CngKeyBlobFormat]::Pkcs8PrivateBlob)
    $keyBase64 = [Convert]::ToBase64String(
        $pkcs8, [Base64FormattingOptions]::InsertLineBreaks)
    "-----BEGIN PRIVATE KEY-----`n$keyBase64`n-----END PRIVATE KEY-----" |
        Set-Content (Join-Path $OutputDirectory "server.key") -Encoding ascii

    Write-Host "证书已生成:"
    Write-Host "  $OutputDirectory\server.crt"
    Write-Host "  $OutputDirectory\server.key  (仅用于开发测试)"
    Write-Host "  指纹: $($certificate.Thumbprint)"
}
finally {
    Remove-Item "Cert:\CurrentUser\My\$($certificate.Thumbprint)" -Force -ErrorAction SilentlyContinue
}

param(
    [Parameter(Mandatory)] [string]$AgoraEnv,
    [Parameter(Mandatory)] [string]$HostAddress,
    [Parameter(Mandatory)] [string]$DeviceAddress
)

$ErrorActionPreference = 'Stop'
$TuliEnvFile = (Resolve-Path -LiteralPath $AgoraEnv).Path
$env:TULI_VOICE_HOST = $HostAddress
$env:TULI_DEVICE_IP = $DeviceAddress
$env:TULI_TLS_CERT = Join-Path $PSScriptRoot 'tuli-voice-cert.pem'
$env:TULI_TLS_KEY = Join-Path $PSScriptRoot 'tuli-voice-key.pem'
& node "--env-file=$TuliEnvFile" (Join-Path $PSScriptRoot 'service.mjs')
exit $LASTEXITCODE

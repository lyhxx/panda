[CmdletBinding()]
param(
    [string]$QtRoot = "",
    [string]$BuildDirectory = "build/windows-msvc-desktop",
    [string]$HostExecutable = "build/native-msvc/Release/panda_host.exe",
    [string]$MeanVC2Root = "",
    [string]$VoicesRoot = "",
    [switch]$Wait
)

# Starts the Qt desktop from a source checkout against the native host.
# Runtime layout (for a packaged build) is: panda_desktop.exe, panda_host.exe
# and the runtime DLLs in one folder; this script only wires the developer
# build folders through PANDA_HOST / PATH. No Python or conda is involved.
$ErrorActionPreference = "Stop"
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot ".."))

if ([string]::IsNullOrWhiteSpace($QtRoot)) {
    $candidate = Join-Path $repoRoot ".tools\Qt\6.8.3\msvc2022_64"
    if (Test-Path -LiteralPath $candidate -PathType Container) {
        $QtRoot = $candidate
    }
    else {
        $QtRoot = Join-Path $repoRoot "..\.tools\Qt\6.8.3\msvc2022_64"
    }
}
$QtRoot = (Resolve-Path -LiteralPath $QtRoot).Path
$executable = Join-Path $repoRoot "$BuildDirectory\desktop\Release\panda_desktop.exe"
if (-not (Test-Path -LiteralPath $executable -PathType Leaf)) {
    throw "Development desktop executable was not found: $executable (build it first)"
}
$hostPath = Join-Path $repoRoot $HostExecutable
if (-not (Test-Path -LiteralPath $hostPath -PathType Leaf)) {
    throw "Native host executable was not found: $hostPath (build native/ first)"
}
if ([string]::IsNullOrWhiteSpace($MeanVC2Root)) {
    $MeanVC2Root = Join-Path $repoRoot "..\deps\MeanVC2"
}
$MeanVC2Root = (Resolve-Path -LiteralPath $MeanVC2Root).Path
if ([string]::IsNullOrWhiteSpace($VoicesRoot)) {
    $VoicesRoot = Join-Path $repoRoot "dist\Panda\voices"
}
if (-not (Test-Path -LiteralPath $VoicesRoot -PathType Container)) {
    New-Item -ItemType Directory -Path $VoicesRoot -Force | Out-Null
}
$VoicesRoot = (Resolve-Path -LiteralPath $VoicesRoot).Path
$torchLib = Join-Path $repoRoot ".tools\libtorch\lib"
if (-not (Test-Path -LiteralPath $torchLib -PathType Container)) {
    throw "LibTorch runtime directory was not found: $torchLib"
}
$ortLib = Join-Path $repoRoot ".tools\ref\ort\extracted\onnxruntime-win-x64-1.22.0\lib"
if (-not (Test-Path -LiteralPath $ortLib -PathType Container)) { $ortLib = "" }

$env:PATH = (Join-Path $QtRoot "bin") + [IO.Path]::PathSeparator +
    $torchLib + [IO.Path]::PathSeparator + $env:PATH
if ($ortLib -ne "") { $env:PATH = $ortLib + [IO.Path]::PathSeparator + $env:PATH }
$env:PANDA_HOST = $hostPath
$env:PANDA_MEANVC2_ROOT = $MeanVC2Root
$env:PANDA_VOICES_ROOT = $VoicesRoot

Write-Host "Starting Panda development build (native host)"
Write-Host "Desktop: $executable"
Write-Host "Host:    $hostPath"
Write-Host "Models:  $MeanVC2Root"
Write-Host "Voices:  $VoicesRoot"

if ($Wait) {
    & $executable
}
else {
    Start-Process -FilePath $executable -WorkingDirectory (Split-Path -Parent $executable)
}

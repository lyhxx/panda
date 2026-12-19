[CmdletBinding()]
param(
    [string]$VoicePackSource = "",
    [string]$OutputDirectory = "",
    [string]$Version = "",
    # Private voice ids are supplied explicitly by the local maintainer; the
    # public repository does not ship or enumerate private voice packs.
    [string[]]$VoiceIds = @()
)

# Builds PRIVATE local voice archives that are never part of the public dist/
# release: one archive per requested voice pack, each containing
#   voices\<id>\...
# so the owner can extract it into a Panda folder locally. Output defaults to
# <repo>\local_private_voices (outside dist\, not listed in public
# SHA256SUMS, not referenced by public README). Do not commit the output.
$ErrorActionPreference = "Stop"
$NL = [Environment]::NewLine
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot ".."))
function Join-Repo([string]$path) {
    if ([IO.Path]::IsPathRooted($path)) { return [IO.Path]::GetFullPath($path) }
    return [IO.Path]::GetFullPath((Join-Path $repoRoot $path))
}
function Require-File([string]$path, [string]$label) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "$label was not found: $path" }
    return (Resolve-Path -LiteralPath $path).Path
}
function Require-Dir([string]$path, [string]$label) {
    if (-not (Test-Path -LiteralPath $path -PathType Container)) { throw "$label was not found: $path" }
    return (Resolve-Path -LiteralPath $path).Path
}
function Sha256([string]$path) {
    return (Get-FileHash -Algorithm SHA256 -LiteralPath $path).Hash.ToLowerInvariant()
}
function Write-Utf8([string]$path, [string]$text) {
    $utf8 = New-Object System.Text.UTF8Encoding($false)
    [IO.File]::WriteAllText($path, $text, $utf8)
}
function Remove-Generated([string]$path, [string]$allowedRoot) {
    if (-not (Test-Path -LiteralPath $path)) { return }
    $full = [IO.Path]::GetFullPath($path)
    $root = [IO.Path]::GetFullPath($allowedRoot)
    if (-not $full.StartsWith($root, [StringComparison]::OrdinalIgnoreCase)) {
        throw "Refusing to remove unexpected path outside $root : $full"
    }
    $resolved = (Resolve-Path -LiteralPath $full).Path
    if ($resolved -ne $full) { throw "Refusing to remove non-canonical path: $resolved" }
    Remove-Item -LiteralPath $resolved -Recurse -Force
}

if ([string]::IsNullOrWhiteSpace($Version)) {
    $versionHeader = Get-Content -LiteralPath (Join-Path $repoRoot "core\include\panda\version.hpp") -Raw
    if ($versionHeader -notmatch 'Version\{\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*\}') {
        throw "Could not parse Version{major, minor, patch} from core/include/panda/version.hpp"
    }
    $Version = "$($Matches[1]).$($Matches[2]).$($Matches[3])"
}
$Base = "Panda-$Version"
if ([string]::IsNullOrWhiteSpace($VoicePackSource)) { $VoicePackSource = Join-Path $repoRoot ".tools\real_voices" }
$VoicePackSource = Require-Dir $VoicePackSource "Voice pack source"
if ([string]::IsNullOrWhiteSpace($OutputDirectory)) { $OutputDirectory = Join-Path $repoRoot "local_private_voices" }
$outDir = Join-Repo $OutputDirectory
$distRoot = [IO.Path]::GetFullPath((Join-Path $repoRoot "dist"))
if ($outDir.Equals($distRoot, [StringComparison]::OrdinalIgnoreCase) -or $outDir.StartsWith($distRoot + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) {
    throw "Private voice archives must stay outside the public dist folder: $outDir"
}
$ids = @($VoiceIds | Where-Object { -not [string]::IsNullOrWhiteSpace($_) } | ForEach-Object { $_.Trim() } | Select-Object -Unique)
if ($ids.Count -eq 0) { throw "No private voice ids were requested" }
if ($ids -contains "testfemale") { throw "testfemale is the built-in public voice and must not be packaged as a private archive" }
foreach ($id in $ids) {
    if ($id -notmatch '^[A-Za-z0-9_-]+$') { throw "Unsafe voice id: $id" }
}
New-Item -ItemType Directory -Path $outDir -Force | Out-Null
$stagingParent = Join-Path $repoRoot ".tools\release_staging\private_voices"
New-Item -ItemType Directory -Path $stagingParent -Force | Out-Null
$stageRoot = Join-Path $stagingParent $Version
Remove-Generated $stageRoot $stagingParent
New-Item -ItemType Directory -Path $stageRoot -Force | Out-Null
$tar = Join-Path $env:SystemRoot "System32\tar.exe"
if (-not (Test-Path -LiteralPath $tar -PathType Leaf)) { throw "tar.exe was not found at $tar" }
$shaLines = New-Object System.Collections.Generic.List[string]
$report = New-Object System.Collections.Generic.List[string]
$report.Add("private_voice_version=$Version")
$report.Add("private_voice_output=$outDir")
foreach ($id in $ids) {
    $packSrc = Require-Dir (Join-Path $VoicePackSource $id) "Private voice pack ($id)"
    $manifestPath = Require-File (Join-Path $packSrc "manifest.json") "Private voice manifest ($id)"
    $manifest = Get-Content -LiteralPath $manifestPath -Raw -Encoding UTF8 | ConvertFrom-Json
    if ([string]$manifest.id -ne $id) { throw "Private voice manifest id mismatch for ${id}: got $($manifest.id)" }
    if (-not $manifest.files) { throw "Private voice manifest lists no files: $manifestPath" }
    $listed = @($manifest.files | ForEach-Object { ([string]$_.path) -replace "/", "\" })
    foreach ($file in $manifest.files) {
        $rel = ([string]$file.path) -replace "/", "\"
        if ([IO.Path]::IsPathRooted($rel) -or $rel -match '(^|\\)\.\.(\\|$)') { throw "Private voice manifest contains an unsafe path: $($file.path)" }
        $filePath = Require-File (Join-Path $packSrc $rel) "Private voice file $($file.path) in $id"
        $info = Get-Item -LiteralPath $filePath
        if ($info.Length -ne [long]$file.size) { throw "Private voice size mismatch: $($file.path) in $id" }
        $actual = Sha256 $filePath
        if ($actual -ne ([string]$file.sha256).ToLowerInvariant()) { throw "Private voice SHA-256 mismatch: $($file.path) in $id" }
    }
    $sourceFiles = @(Get-ChildItem -LiteralPath $packSrc -Recurse -File)
    foreach ($sourceFile in $sourceFiles) {
        $sourceRel = $sourceFile.FullName.Substring($packSrc.Length + 1)
        if ($sourceRel -ne "manifest.json" -and $listed -notcontains $sourceRel) { throw "Private voice pack $id contains an unlisted file: $sourceRel" }
    }
    $packParent = Join-Path $stageRoot $id
    $voicesDir = Join-Path $packParent "voices"
    New-Item -ItemType Directory -Path $voicesDir -Force | Out-Null
    Copy-Item -LiteralPath $packSrc -Destination $voicesDir -Recurse -Force
    $stagedPack = Join-Path $voicesDir $id
    $stagedFiles = @(Get-ChildItem -LiteralPath $stagedPack -Recurse -File)
    if ($stagedFiles.Count -ne ($listed.Count + 1)) { throw "Private voice stage file count mismatch for $id" }
    $zipName = "$Base-private-voice-$id.zip"
    $zipPath = Join-Path $outDir $zipName
    Remove-Generated $zipPath $outDir
    Push-Location $packParent
    try { & $tar -a -c -f $zipPath "voices" } finally { Pop-Location }
    if ($LASTEXITCODE -ne 0) { throw "tar.exe failed to create $zipPath (exit $LASTEXITCODE)" }
    $zipInfo = Get-Item -LiteralPath $zipPath
    $sha = Sha256 $zipPath
    $shaLines.Add("$sha  $zipName")
    $report.Add("private_voice_id=$id")
    $report.Add("private_voice_display_name=$([string]$manifest.name)")
    $report.Add("private_voice_archive=$zipPath")
    $report.Add("private_voice_archive_bytes=$($zipInfo.Length)")
    $report.Add("private_voice_archive_sha256=$sha")
    $report.Add("private_voice_files=$($stagedFiles.Count)")
}
$sumsPath = Join-Path $outDir "private-voices-SHA256SUMS.txt"
Write-Utf8 $sumsPath (($shaLines -join $NL) + $NL)
$report.Add("private_voice_count=$($ids.Count)")
$report.Add("private_voice_sha256sums=$sumsPath")
$report | ForEach-Object { Write-Host $_ }
Write-Output "PACKAGE_PRIVATE_VOICES_COMPLETE"

[CmdletBinding()]
param(
    [string]$QtRoot = "",
    [string]$DesktopBuild = "build\windows-msvc-desktop",
    [string]$NativeBuild = "build\native-msvc",
    [string]$MeanVC2Root = "",
    [string]$OrtRoot = "",
    [string]$DenoiseModelDir = "",
    [string]$VoicePackSource = "",
    [string]$BuiltinVoiceId = "testfemale",
    [string]$LauncherExe = "",
    [string[]]$PublicImages = @(),
    [string]$VcRuntimeDir = "",
    [string]$OutputDirectory = "dist",
    [switch]$SkipZip,
    [switch]$AllowMissingDocs
)

# Builds the PUBLIC portable split release for GitHub:
#   Panda-<version>-Windows-x64-portable.zip  main app + Win32 bootstrap + single built-in test voice
#   Panda-<version>-Windows-x64-runtime.zip   Qt / LibTorch / ONNX Runtime / MSVC CRT
#   Panda-<version>-Windows-x64-models.zip    plaintext MeanVC2 + DeepFilterNet3 models
# No installer EXE, no monolithic all-in-one archive and no voices ZIP are
# produced. The two dependency archives extract to runtime\ and models\ beside
# the app. Only the built-in test voice is published; other voice packs are
# private local archives made by scripts/package_private_voices.ps1 outside dist.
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
function Copy-LicenseBundle([string]$targetRoot) {
    # Every public archive carries LICENSE + NOTICE at its root and the complete
    # third_party/notices directory under docs/notices, so standalone downloads
    # (portable, runtime or models) are self-contained for attribution.
    Copy-Item -LiteralPath (Join-Path $repoRoot "LICENSE") -Destination (Join-Path $targetRoot "LICENSE") -Force
    Copy-Item -LiteralPath (Join-Path $repoRoot "NOTICE") -Destination (Join-Path $targetRoot "NOTICE") -Force
    $noticesTarget = Join-Path $targetRoot "docs\notices"
    New-Item -ItemType Directory -Path $noticesTarget -Force | Out-Null
    $noticesSrc = Join-Path $repoRoot "third_party\notices"
    Get-ChildItem -LiteralPath $noticesSrc -File | ForEach-Object {
        Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $noticesTarget $_.Name) -Force
    }
    # third_party/notices/nlohmann-json-MIT.txt is already the MIT text; do not
    # add a duplicate copy, so docs/notices mirrors third_party/notices exactly.
}

$versionHeader = Get-Content -LiteralPath (Join-Path $repoRoot "core\include\panda\version.hpp") -Raw
if ($versionHeader -notmatch 'Version\{\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*\}') {
    throw "Could not parse Version{major, minor, patch} from core/include/panda/version.hpp"
}
$Version = "$($Matches[1]).$($Matches[2]).$($Matches[3])"
$Base = "Panda-$Version-Windows-x64"

if ([string]::IsNullOrWhiteSpace($QtRoot)) { $QtRoot = Join-Path $repoRoot ".tools\Qt\6.8.3\msvc2022_64" }
$QtRoot = Require-Dir $QtRoot "Qt root"
$qtVersion = Split-Path (Split-Path $QtRoot -Parent) -Leaf
if ([string]::IsNullOrWhiteSpace($MeanVC2Root)) { $MeanVC2Root = Join-Path $repoRoot "..\deps\MeanVC2" }
$MeanVC2Root = Require-Dir $MeanVC2Root "MeanVC2 model root"
if ([string]::IsNullOrWhiteSpace($OrtRoot)) { $OrtRoot = Join-Path $repoRoot ".tools\ref\ort\extracted\onnxruntime-win-x64-1.22.0" }
$OrtRoot = Require-Dir $OrtRoot "ONNX Runtime SDK root"
if ([string]::IsNullOrWhiteSpace($DenoiseModelDir)) { $DenoiseModelDir = Join-Path $repoRoot ".tools\models\dfn3_lowlatency" }
$DenoiseModelDir = Require-Dir $DenoiseModelDir "DeepFilterNet3 model directory"
if ([string]::IsNullOrWhiteSpace($VoicePackSource)) { $VoicePackSource = Join-Path $repoRoot ".tools\real_voices" }
$VoicePackSource = Require-Dir $VoicePackSource "voice pack source directory"

$desktopExe = Require-File (Join-Path $repoRoot (Join-Path $DesktopBuild "desktop\Release\panda_desktop.exe")) "Desktop executable"
$hostExe = Require-File (Join-Path $repoRoot (Join-Path $NativeBuild "Release\panda_host.exe")) "Native host executable"
if ([string]::IsNullOrWhiteSpace($LauncherExe)) { $LauncherExe = Join-Path $repoRoot (Join-Path $DesktopBuild "desktop\Release\panda_launcher.exe") }
$bootstrapExe = Require-File $LauncherExe "Win32 portable bootstrap executable (panda_launcher.exe)"
$windeployqt = Require-File (Join-Path $QtRoot "bin\windeployqt.exe") "windeployqt.exe"
$torchLibDir = Require-Dir (Join-Path $repoRoot ".tools\libtorch\lib") "LibTorch runtime directory"
$launcher = Require-File (Join-Path $repoRoot "scripts\Start-Panda.cmd") "portable launcher Start-Panda.cmd"
$ortDll = Require-File (Join-Path $OrtRoot "lib\onnxruntime.dll") "ONNX Runtime runtime DLL"
$ortDllSha = Sha256 $ortDll
if ($ortDllSha -ne "579b636403983254346a5c1d80bd28f1519cd1e284cd204f8d4ff41f8d711559") {
    throw "Unexpected onnxruntime.dll SHA-256: $ortDllSha"
}
$ortDllBytes = (Get-Item -LiteralPath $ortDll).Length

if ([string]::IsNullOrWhiteSpace($VcRuntimeDir)) {
    $candidates = @()
    if ($env:VCToolsRedistDir) { $candidates += (Join-Path $env:VCToolsRedistDir "x64\Microsoft.VC143.CRT") }
    $redistRoot = "C:\BuildTools\VS2022\VC\Redist\MSVC"
    if (Test-Path -LiteralPath $redistRoot -PathType Container) {
        Get-ChildItem -LiteralPath $redistRoot -Directory | Sort-Object Name -Descending | ForEach-Object {
            $candidates += (Join-Path $_.FullName "x64\Microsoft.VC143.CRT")
        }
    }
    $VcRuntimeDir = $candidates | Where-Object { Test-Path -LiteralPath $_ -PathType Container } | Select-Object -First 1
}
$VcRuntimeDir = Require-Dir $VcRuntimeDir "MSVC runtime directory"

$distRoot = [IO.Path]::GetFullPath((Join-Path $repoRoot "dist"))
$outDir = Join-Repo $OutputDirectory
if (-not $outDir.StartsWith($distRoot, [StringComparison]::OrdinalIgnoreCase)) {
    throw "OutputDirectory must stay under $distRoot (got $outDir)"
}
New-Item -ItemType Directory -Path $outDir -Force | Out-Null
$stagingParent = Join-Path $repoRoot ".tools\release_staging"
New-Item -ItemType Directory -Path $stagingParent -Force | Out-Null
$stageRoot = Join-Path $stagingParent $Version
Remove-Generated $stageRoot $stagingParent
New-Item -ItemType Directory -Path $stageRoot -Force | Out-Null
$portableParent = Join-Path $stageRoot "portable"
$portableStage = Join-Path $portableParent "Panda-$Version"
$runtimeStage = Join-Path $stageRoot "runtime"
$modelsStage = Join-Path $stageRoot "models"
foreach ($dir in @($portableStage, $runtimeStage, $modelsStage)) {
    New-Item -ItemType Directory -Path $dir -Force | Out-Null
}

# --- Plaintext models: validate every SHA-256 before/after staging -----------
$modelSpecs = @(
    @{ Rel = "preprocess\ckpts\fastu2pp_160ms.pt"; Expected = "9a372c1b7178f564a15da1cd36901d7d0c9081a2fabf53cb6cc0d971deca4928"; Root = $MeanVC2Root },
    @{ Rel = "ckpts\vocos\vocos.pt"; Expected = "df1f2ba9f7ac35c96832579421ee1ed913a68c3a1d2f8a6536739f902f194a93"; Root = $MeanVC2Root },
    @{ Rel = "ckpts\pretrained_models\meanvc2_120ms_40ms_dit.pt"; Expected = "32cdae1df75adee55c3438d4c98c69462f1dd9ff2d9b096571d3877beb7bb9b3"; Root = $MeanVC2Root },
    @{ Rel = "ckpts\fbank80.pt"; Expected = "41afa51050f9efb51876bd24c59d7aad716ac5eddd2d59248b1916f7dbf9ea5e"; Root = $MeanVC2Root },
    @{ Rel = "denoise\config.ini"; SrcRel = "config.ini"; Expected = "582f4ff77fc42b20e623d09937d0fec1727e1750780627d8156b17684f7595ce"; Root = $DenoiseModelDir },
    @{ Rel = "denoise\enc_feat.onnx"; SrcRel = "enc_feat.onnx"; Expected = "f30318805d32eb0d8c1bf15b602a4e6d9fcd9e1325132d4ee25de5088d745e27"; Root = $DenoiseModelDir },
    @{ Rel = "denoise\enc_post.onnx"; SrcRel = "enc_post.onnx"; Expected = "377a5e354ff0b3ad0de9abe683afe61874a4e1094e8645bd783038590c8f79fe"; Root = $DenoiseModelDir },
    @{ Rel = "denoise\erb_dec.onnx"; SrcRel = "erb_dec.onnx"; Expected = "f9edf96638d421cb9f990d17240db1ca6e4d1ba7b150f376c5783f7a457a590b"; Root = $DenoiseModelDir },
    @{ Rel = "denoise\df_dec.onnx"; SrcRel = "df_dec.onnx"; Expected = "d961cec9e1992a5cd1bcc7c19d366e7ff490ff70ce7b0d9fbf4f5902e3eabd9a"; Root = $DenoiseModelDir }
)
$manifestLines = New-Object System.Collections.Generic.List[string]
$modelBytes = 0L
foreach ($spec in $modelSpecs) {
    $srcRel = $spec.Rel
    if ($spec.ContainsKey("SrcRel")) { $srcRel = $spec.SrcRel }
    $src = Require-File (Join-Path $spec.Root $srcRel) ("Model " + $spec.Rel)
    $dst = Join-Path $modelsStage $spec.Rel
    New-Item -ItemType Directory -Path (Split-Path -Parent $dst) -Force | Out-Null
    Copy-Item -LiteralPath $src -Destination $dst
    $actual = Sha256 $dst
    if ($actual -ne $spec.Expected) {
        throw "Unexpected SHA-256 for $($spec.Rel): $actual (expected $($spec.Expected))"
    }
    $manifestLines.Add("$actual  $($spec.Rel -replace '\\', '/')")
    $modelBytes += (Get-Item -LiteralPath $dst).Length
}
Write-Utf8 (Join-Path $modelsStage "models.sha256") (($manifestLines -join $NL) + $NL)
Write-Utf8 (Join-Path $modelsStage "README.txt") (
    "Panda models (plaintext, no .enc) - version $Version" + $NL +
    "===============================================" + $NL + $NL +
    "Extract this archive so that this folder is the 'models' folder next to" + $NL +
    "panda_desktop.exe. The app finds models through PANDA_MEANVC2_ROOT or" + $NL +
    "the packaged layout; Start-Panda.cmd sets it automatically." + $NL + $NL +
    "MeanVC2 models are Apache-2.0; Vocos is MIT. The four DeepFilterNet3" + $NL +
    "low-latency ONNX files are MODIFIED derivatives of the official _ll models:" + $NL +
    "GRU state ports were lifted and the encoder was split; weights and operators" + $NL +
    "are unchanged. See docs/notices/deepfilternet-NOTICE.txt. ONNX Runtime is MIT." + $NL +
    "Full texts are in LICENSE, NOTICE and docs/notices inside this models archive." + $NL
)

# --- Built-in voice: the public archive carries only the test voice --------
# Other packs are intentionally NOT read from $VoicePackSource here. They are
# private local artifacts; see scripts/package_private_voices.ps1.
$publicVoicesDir = Join-Path $portableStage "voices"
New-Item -ItemType Directory -Path $publicVoicesDir -Force | Out-Null
$builtinVoiceSrc = Require-Dir (Join-Path $VoicePackSource $BuiltinVoiceId) "Built-in voice pack ($BuiltinVoiceId)"
$builtinVoiceManifestPath = Require-File (Join-Path $builtinVoiceSrc "manifest.json") "Built-in voice manifest"
$builtinVoiceManifest = Get-Content -LiteralPath $builtinVoiceManifestPath -Raw -Encoding UTF8 | ConvertFrom-Json
if ([string]$builtinVoiceManifest.id -ne $BuiltinVoiceId) {
    throw "Built-in voice manifest id mismatch: expected $BuiltinVoiceId, got $($builtinVoiceManifest.id)"
}
if (-not $builtinVoiceManifest.files) { throw "Built-in voice manifest lists no files: $builtinVoiceManifestPath" }
foreach ($file in $builtinVoiceManifest.files) {
    $rel = ([string]$file.path) -replace '/', '\'
    if ([IO.Path]::IsPathRooted($rel) -or $rel -match '(^|\\)\.\.(\\|$)') { throw "Built-in voice manifest contains an unsafe path: $($file.path)" }
    $filePath = Require-File (Join-Path $builtinVoiceSrc $rel) "Built-in voice file $($file.path)"
    $info = Get-Item -LiteralPath $filePath
    if ($info.Length -ne [long]$file.size) { throw "Built-in voice size mismatch: $($file.path)" }
    $actual = Sha256 $filePath
    if ($actual -ne ([string]$file.sha256).ToLowerInvariant()) { throw "Built-in voice SHA-256 mismatch: $($file.path)" }
}
# Copy the whole pack (manifest.json plus every asset listed in it) into the
# portable root; never copy sibling folders or private packs.
Copy-Item -LiteralPath $builtinVoiceSrc -Destination $publicVoicesDir -Recurse -Force
$builtinVoiceTarget = Join-Path $publicVoicesDir $BuiltinVoiceId
if (-not (Test-Path -LiteralPath (Join-Path $builtinVoiceTarget "manifest.json") -PathType Leaf)) {
    throw "Built-in voice pack was not staged into $builtinVoiceTarget"
}
$publicVoiceDirs = @(Get-ChildItem -LiteralPath $publicVoicesDir -Directory | ForEach-Object { $_.Name })
if ($publicVoiceDirs.Count -ne 1 -or $publicVoiceDirs[0] -ne $BuiltinVoiceId) {
    throw "Public voices folder must contain only '$BuiltinVoiceId'; found: $($publicVoiceDirs -join ', ')"
}
$builtinVoiceFiles = @(Get-ChildItem -LiteralPath $builtinVoiceTarget -Recurse -File)
$builtinVoiceFileCount = $builtinVoiceFiles.Count
$builtinVoiceBytes = ($builtinVoiceFiles | Measure-Object -Property Length -Sum).Sum
$builtinVoiceName = [string]$builtinVoiceManifest.name
$builtinVoiceListed = @($builtinVoiceManifest.files | ForEach-Object { ([string]$_.path) -replace '/', '\' })
foreach ($stagedFile in $builtinVoiceFiles) {
    $stagedRel = $stagedFile.FullName.Substring($builtinVoiceTarget.Length + 1)
    if ($stagedRel -ne 'manifest.json' -and $builtinVoiceListed -notcontains $stagedRel) {
        throw "Built-in voice pack contains an unlisted file: $stagedRel"
    }
}

# --- Portable main archive: executables, launcher, docs, placeholders ------
# Final portable roles:
#   panda_desktop.exe      Win32 bootstrap users double-click; sets runtime env,
#                          then CreateProcessW(<root>\panda_desktop_app.exe)
#   panda_desktop_app.exe  real Qt GUI build
#   panda_host.exe         native inference/audio worker
Copy-Item -LiteralPath $bootstrapExe -Destination (Join-Path $portableStage "panda_desktop.exe")
Copy-Item -LiteralPath $desktopExe -Destination (Join-Path $portableStage "panda_desktop_app.exe")
Copy-Item -LiteralPath $hostExe -Destination (Join-Path $portableStage "panda_host.exe")
if ((Sha256 (Join-Path $portableStage "panda_desktop.exe")) -eq (Sha256 (Join-Path $portableStage "panda_desktop_app.exe"))) {
    throw "panda_desktop.exe (bootstrap) and panda_desktop_app.exe (Qt GUI) must be different binaries"
}
# Windows searches System32 before PATH for imported DLLs. This dev machine (and
# some Windows images) has an older onnxruntime.dll there, so ORT 1.22 must sit
# in the application directory to win for panda_host.exe. It is only ~12 MB.
Copy-Item -LiteralPath $ortDll -Destination (Join-Path $portableStage "onnxruntime.dll")
Copy-Item -LiteralPath $launcher -Destination (Join-Path $portableStage "Start-Panda.cmd")
# Start-Panda.cmd is copied verbatim from scripts\Start-Panda.cmd. Validate the
# staged copy so a future edit cannot silently reintroduce parenthesized
# if-blocks: cmd.exe expands %VAR% before parsing a block, so an install path
# containing "(" or ")" (for example "Panda (2.0.0)") breaks such a script.
$stagedLauncherPath = Join-Path $portableStage "Start-Panda.cmd"
$stagedLauncher = [IO.File]::ReadAllText($stagedLauncherPath)
$requiredLauncherLines = @(
    'if not exist "%PANDA_QT%\Qt6Core.dll" goto :missing_runtime',
    'if not exist "%PANDA_ROOT%panda_desktop_app.exe" goto :missing_desktop',
    'if not exist "%PANDA_ROOT%panda_host.exe" goto :missing_desktop',
    'if not exist "%PANDA_ROOT%models\preprocess\ckpts\fastu2pp_160ms.pt" goto :missing_models',
    'set "PANDA_HOST=%PANDA_ROOT%panda_host.exe"',
    'start "" "%PANDA_ROOT%panda_desktop_app.exe" %*'
)
foreach ($requiredLauncherLine in $requiredLauncherLines) {
    if ($stagedLauncher -notmatch [regex]::Escape($requiredLauncherLine)) {
        throw "Staged Start-Panda.cmd is missing required launcher line: $requiredLauncherLine"
    }
}
if ($stagedLauncher -match '(?m)^\s*if\b[^\r\n]*\(\s*$') {
    throw "Staged Start-Panda.cmd must not contain parenthesized if-blocks (breaks install paths containing parentheses)"
}
New-Item -ItemType File -Path (Join-Path $portableStage "portable") -Force | Out-Null
foreach ($doc in @("README.md", "LICENSE", "NOTICE", "CHANGELOG.md")) {
    $srcDoc = Join-Path $repoRoot $doc
    if (Test-Path -LiteralPath $srcDoc -PathType Leaf) { Copy-Item -LiteralPath $srcDoc -Destination (Join-Path $portableStage $doc) }
}
$docsStage = Join-Path $portableStage "docs"
New-Item -ItemType Directory -Path $docsStage -Force | Out-Null
foreach ($doc in @("DEVELOPMENT.md", "THIRD_PARTY_NOTICES.md", "VOICE_PACK_GUIDE.md", "RESPONSIBLE_USE.md")) {
    $srcDoc = Join-Path $repoRoot "docs\$doc"
    if (Test-Path -LiteralPath $srcDoc -PathType Leaf) {
        Copy-Item -LiteralPath $srcDoc -Destination (Join-Path $docsStage $doc)
    } elseif ($AllowMissingDocs) {
        Write-Warning "Required public doc not found yet (allowed by -AllowMissingDocs): docs\$doc"
    } else {
        throw "Required public documentation was not found: docs\$doc"
    }
}
# Final screenshots only: root photographs the FINAL staging build, docs-architect
# embeds those new images in README/DEVELOPMENT, and only the names listed in
# -PublicImages are copied. Old docs\images files are never copied wholesale.
$imagesSrc = Join-Path $repoRoot "docs\images"
$imagesStage = Join-Path $docsStage "images"
if ($PublicImages.Count -eq 0) {
    if ($AllowMissingDocs) {
        Write-Warning "Final public screenshot list (-PublicImages) is empty; dry-run excludes docs\images (old screenshots must not ship)."
    } else {
        throw "Final public screenshot list (-PublicImages) is empty. Capture new screenshots from the final staging build and configure their file names before strict packaging."
    }
} else {
    New-Item -ItemType Directory -Path $imagesStage -Force | Out-Null
    foreach ($img in $PublicImages) {
        if ($img -notmatch '^[A-Za-z0-9_.-]+\.(png|jpg|jpeg|webp)$') { throw "Invalid final screenshot file name: $img" }
        $srcImg = Require-File (Join-Path $imagesSrc $img) "Final public screenshot"
        if ((Get-Item -LiteralPath $srcImg).Length -le 0) { throw "Final public screenshot is empty: $img" }
        Copy-Item -LiteralPath $srcImg -Destination (Join-Path $imagesStage $img) -Force
    }
}
Copy-LicenseBundle $portableStage
New-Item -ItemType Directory -Path (Join-Path $portableStage "runtime") -Force | Out-Null
New-Item -ItemType Directory -Path (Join-Path $portableStage "models") -Force | Out-Null
New-Item -ItemType Directory -Path (Join-Path $portableStage "voices") -Force | Out-Null
Write-Utf8 (Join-Path $portableStage "runtime\README.txt") (
    "Runtime dependencies are distributed separately in $Base-runtime.zip." + $NL +
    "Extract that archive into this Panda folder (merge 'runtime') so that" + $NL +
    "runtime\qt\bin\Qt6Core.dll, runtime\torch\torch_cpu.dll," + $NL +
    "runtime\ort\onnxruntime.dll and runtime\crt\*.dll exist." + $NL +
    "Then double-click Start-Panda.cmd." + $NL
)
Write-Utf8 (Join-Path $portableStage "models\README.txt") (
    "Models are distributed separately in $Base-models.zip." + $NL +
    "Extract that archive into this Panda folder (merge 'models') so that" + $NL +
    "models\preprocess\ckpts\fastu2pp_160ms.pt exists. The plaintext model" + $NL +
    "files and models/models.sha256 will then be available in this folder." + $NL
)
Write-Utf8 (Join-Path $portableStage "voices\README.txt") (
    "Built-in voice pack: $BuiltinVoiceId ($builtinVoiceName)" + $NL +
    "==============================================" + $NL + $NL +
    "This public package includes only the built-in test voice pack under" + $NL +
    "voices\$BuiltinVoiceId. It is ready to use and needs no separate voices ZIP." + $NL + $NL +
    "Additional compatible local voice packs may be installed by extracting" + $NL +
    "a pack so that voices\<id>\manifest.json exists, then restarting Panda." + $NL +
    "Packs are read-only input to the client; pack authoring tools are not" + $NL +
    "included. Only use voices of real people with consent and as permitted" + $NL +
    "by applicable law." + $NL
)

# --- Runtime archive: Qt/QML/plugins, LibTorch, ORT, MSVC CRT --------------
$qtBinStage = Join-Path $runtimeStage "qt\bin"
New-Item -ItemType Directory -Path $qtBinStage -Force | Out-Null
Copy-Item -LiteralPath $desktopExe -Destination (Join-Path $qtBinStage "panda_desktop_app.exe")
$deployLogDir = Join-Path $repoRoot ".tools\logs"
New-Item -ItemType Directory -Path $deployLogDir -Force | Out-Null
$deployOut = Join-Path $deployLogDir "windeployqt.out.log"
$deployErr = Join-Path $deployLogDir "windeployqt.err.log"
$deployArgs = @("--release", "--no-translations", "--qmldir", (Join-Path $repoRoot "desktop\qml"), (Join-Path $qtBinStage "panda_desktop_app.exe"))
$deployProc = Start-Process -FilePath $windeployqt -ArgumentList $deployArgs -Wait -PassThru -NoNewWindow -RedirectStandardOutput $deployOut -RedirectStandardError $deployErr
if ($deployProc.ExitCode -ne 0) {
    if (Test-Path -LiteralPath $deployErr) { Get-Content -LiteralPath $deployErr | Select-Object -Last 20 | ForEach-Object { Write-Host $_ } }
    throw "windeployqt failed with exit code $($deployProc.ExitCode)"
}
Remove-Item -LiteralPath (Join-Path $qtBinStage "panda_desktop_app.exe") -Force
if (-not (Test-Path -LiteralPath (Join-Path $qtBinStage "Qt6Core.dll") -PathType Leaf)) { throw "windeployqt did not deploy Qt6Core.dll into runtime\qt\bin" }
if (-not (Test-Path -LiteralPath (Join-Path $qtBinStage "qml") -PathType Container)) { throw "windeployqt did not deploy the QML modules into runtime\qt\bin\qml" }
$runtimeForbiddenExe = @(Get-ChildItem -LiteralPath $runtimeStage -Recurse -File | Where-Object { $_.Extension -in ".exe", ".cmd", ".bat" })
if ($runtimeForbiddenExe.Count -gt 0) { throw "Runtime archive must not contain executables or launchers: $($runtimeForbiddenExe[0].FullName)" }

$torchStage = Join-Path $runtimeStage "torch"
New-Item -ItemType Directory -Path $torchStage -Force | Out-Null
$torchCount = 0
Get-ChildItem -LiteralPath $torchLibDir -Filter "*.dll" -File | ForEach-Object {
    Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $torchStage $_.Name)
    $torchCount++
}
if ($torchCount -lt 5) { throw "LibTorch DLL collection looks incomplete ($torchCount files)" }
$ortStage = Join-Path $runtimeStage "ort"
New-Item -ItemType Directory -Path $ortStage -Force | Out-Null
Copy-Item -LiteralPath $ortDll -Destination (Join-Path $ortStage "onnxruntime.dll")
$crtStage = Join-Path $runtimeStage "crt"
New-Item -ItemType Directory -Path $crtStage -Force | Out-Null
Get-ChildItem -LiteralPath $VcRuntimeDir -Filter "*.dll" -File | Copy-Item -Destination $crtStage -Force
Write-Utf8 (Join-Path $runtimeStage "README.txt") (
    "Panda runtime dependencies - version $Version" + $NL +
    "==========================================" + $NL + $NL +
    "Extract this archive into the Panda app folder so that it provides" + $NL +
    "runtime\qt\bin (Qt6, QML modules and plugins), runtime\torch (LibTorch)," + $NL +
    "runtime\ort\onnxruntime.dll and runtime\crt (MSVC app-local CRT)." + $NL + $NL +
    "Double-click panda_desktop.exe in the Panda app folder (the Win32 bootstrap" + $NL +
    "sets the bundled PATH/Qt/QML/PANDA environment and starts the Qt GUI), or use" + $NL +
    "Start-Panda.cmd as an equivalent entry. No system PATH, Python, conda, Qt or" + $NL +
    "Visual Studio installation is required." + $NL + $NL +
    "This archive also contains LICENSE, NOTICE and docs\notices with the" + $NL +
    "third-party license texts and attributions." + $NL
)

Copy-LicenseBundle $runtimeStage
Copy-LicenseBundle $modelsStage

# --- Required license/notice/docs validation (fail closed) ------------------
$requiredNoticeFiles = @(
    "qt-LGPL-3.0.txt",
    "qt-GPL-3.0-only.txt",
    "qt-6.8.3-third-party-notices.txt",
    "pytorch-BSD-3-Clause.txt",
    "pytorch-NOTICE.txt",
    "asmjit-LICENSE.txt",
    "onednn-LICENSE.txt",
    "onednn-THIRD-PARTY-PROGRAMS.txt",
    "intel-openmp-NOTICE.txt",
    "miniaudio-MIT-0.txt",
    "onnxruntime-MIT.txt",
    "onnxruntime-ThirdPartyNotices.txt",
    "vocos-MIT.txt",
    "nlohmann-json-MIT.txt",
    "meanvc2-Apache-2.0.txt",
    "meanvc2-NOTICE.txt",
    "deepfilternet-LICENSE",
    "deepfilternet-LICENSE-APACHE.txt",
    "deepfilternet-NOTICE.txt",
    "ffmpeg-LICENSE.md",
    "ffmpeg-COPYING.LGPLv2.1.txt",
    "ffmpeg-NOTICE.txt",
    "mesa-llvmpipe-NOTICE.txt",
    "microsoft-D3Dcompiler-47-NOTICE.txt",
    "microsoft-VC143-CRT-NOTICE.txt",
    "feather-icons-MIT.txt",
    "UPSTREAM-SOURCES.md"
)
# NOTE: if license-reviewer adds new notice files at GO time, they are picked up
# automatically by the 'every source notice' loop below; add any newly mandated
# names to $requiredNoticeFiles as well.
$sourceNoticeFiles = @(Get-ChildItem -LiteralPath (Join-Path $repoRoot "third_party\notices") -File)
foreach ($licenseStage in @(
    @{ Root = $portableStage; Label = "portable" },
    @{ Root = $runtimeStage; Label = "runtime" },
    @{ Root = $modelsStage; Label = "models" }
)) {
    foreach ($licenseName in @("LICENSE", "NOTICE")) {
        $licensePath = Join-Path $licenseStage.Root $licenseName
        if (-not (Test-Path -LiteralPath $licensePath -PathType Leaf)) { throw "$($licenseStage.Label) archive is missing required license file: $licenseName" }
        if ((Sha256 $licensePath) -ne (Sha256 (Join-Path $repoRoot $licenseName))) { throw "$($licenseStage.Label) archive $licenseName differs from the repository copy" }
    }
    $noticeStageDir = Join-Path $licenseStage.Root "docs\notices"
    if (-not (Test-Path -LiteralPath $noticeStageDir -PathType Container)) { throw "$($licenseStage.Label) archive is missing docs\notices" }
    foreach ($requiredNotice in $requiredNoticeFiles) {
        if (-not (Test-Path -LiteralPath (Join-Path $noticeStageDir $requiredNotice) -PathType Leaf)) { throw "$($licenseStage.Label) archive is missing required notice: docs\notices\$requiredNotice" }
    }
    foreach ($sourceNotice in $sourceNoticeFiles) {
        $stagedNotice = Join-Path $noticeStageDir $sourceNotice.Name
        if (-not (Test-Path -LiteralPath $stagedNotice -PathType Leaf)) { throw "$($licenseStage.Label) archive is missing notice from third_party\notices: $($sourceNotice.Name)" }
        if ((Sha256 $stagedNotice) -ne (Sha256 $sourceNotice.FullName)) { throw "$($licenseStage.Label) archive notice differs from third_party\notices: $($sourceNotice.Name)" }
    }
    $stagedNoticeFiles = @(Get-ChildItem -LiteralPath $noticeStageDir -File)
    if ($stagedNoticeFiles.Count -ne $sourceNoticeFiles.Count) { throw "$($licenseStage.Label) archive docs\notices has $($stagedNoticeFiles.Count) files; expected exactly $($sourceNoticeFiles.Count) (mirror of third_party\notices)" }
    $stagedQtLicenses = @($stagedNoticeFiles | Where-Object { $_.Name -like 'qt-6.8.3-LICENSE-*.txt' })
    if ($stagedQtLicenses.Count -lt 42) { throw "$($licenseStage.Label) archive has only $($stagedQtLicenses.Count) qt-6.8.3-LICENSE-*.txt files; expected at least 42" }
}
foreach ($requiredPortableDoc in @("DEVELOPMENT.md", "THIRD_PARTY_NOTICES.md", "VOICE_PACK_GUIDE.md", "RESPONSIBLE_USE.md")) {
    $docPath = Join-Path $docsStage $requiredPortableDoc
    if (-not (Test-Path -LiteralPath $docPath -PathType Leaf)) {
        if ($AllowMissingDocs) { Write-Warning "Portable docs incomplete (allowed by -AllowMissingDocs): docs\$requiredPortableDoc" }
        else { throw "portable archive is missing required public documentation: docs\$requiredPortableDoc" }
    }
}
$finalImagesStage = Join-Path $docsStage "images"
if ($PublicImages.Count -gt 0) {
    $stagedImages = @(Get-ChildItem -LiteralPath $finalImagesStage -File -ErrorAction SilentlyContinue | ForEach-Object { $_.Name })
    foreach ($img in $PublicImages) { if ($stagedImages -notcontains $img) { throw "portable archive is missing final screenshot: docs\images\$img" } }
    foreach ($img in $stagedImages) { if ($PublicImages -notcontains $img) { throw "portable archive contains an unexpected/legacy screenshot: docs\images\$img" } }
} elseif (-not $AllowMissingDocs) {
    throw "portable archive has no configured final screenshots"
}

# --- Build info and zip archives -------------------------------------------
$buildInfo = @(
    "product=Panda native Windows client (panda_desktop + panda_host)"
    "version=$Version"
    "built_at=$([DateTime]::UtcNow.ToString('yyyy-MM-ddTHH:mm:ssZ'))"
    "host_version=panda_host $Version"
    "archive_layout=split: portable (win32 bootstrap + Qt GUI + built-in test voice) + runtime + models (no installer EXE, no voices ZIP)"
    "portable_archive=$Base-portable.zip"
    "runtime_archive=$Base-runtime.zip"
    "models_archive=$Base-models.zip"
    "desktop_entry=panda_desktop.exe"
    "desktop_gui=panda_desktop_app.exe"
    "launcher_kind=win32_bootstrap"
    "host_executable=panda_host.exe"
    "qt_version=$qtVersion"
    "libtorch_dll_count=$torchCount"
    "ort_dll=ort/onnxruntime.dll"
    "ort_dll_app_local=onnxruntime.dll"
    "ort_dll_sha256=$ortDllSha"
    "ort_dll_bytes=$ortDllBytes"
    "denoise_model_pack=dfn3_lowlatency"
    "denoise_default_threads=2"
    "models_sha256_manifest=models/models.sha256"
    "model_bytes=$modelBytes"
    "builtin_voice_count=1"
    "builtin_voice_id=$BuiltinVoiceId"
    "builtin_voice_name=$builtinVoiceName"
    "builtin_voice_file_count=$builtinVoiceFileCount"
    "builtin_voice_bytes=$builtinVoiceBytes"
) -join $NL
Write-Utf8 (Join-Path $portableStage "BUILD-INFO.txt") ($buildInfo + $NL)

$assets = @(
    @{ Name = "$Base-portable.zip"; Parent = $portableParent; Entry = "Panda-$Version"; Label = "portable" },
    @{ Name = "$Base-runtime.zip"; Parent = $stageRoot; Entry = "runtime"; Label = "runtime" },
    @{ Name = "$Base-models.zip"; Parent = $stageRoot; Entry = "models"; Label = "models" }
)
$tar = Join-Path $env:SystemRoot "System32\tar.exe"
if (-not (Test-Path -LiteralPath $tar -PathType Leaf)) { throw "tar.exe was not found at $tar" }
$shaLines = New-Object System.Collections.Generic.List[string]
$report = New-Object System.Collections.Generic.List[string]
$report.Add("release_version=$Version")
$report.Add("base_name=$Base")
$report.Add("models_bytes=$modelBytes")
$report.Add("ort_dll_bytes=$ortDllBytes")
$report.Add("builtin_voice_id=$BuiltinVoiceId")
$report.Add("builtin_voice_name=$builtinVoiceName")
$report.Add("builtin_voice_files=$builtinVoiceFileCount")
$report.Add("builtin_voice_bytes=$builtinVoiceBytes")
foreach ($asset in $assets) {
    $stageFiles = Get-ChildItem -LiteralPath (Join-Path $asset.Parent $asset.Entry) -Recurse -File
    $stageBytes = ($stageFiles | Measure-Object -Property Length -Sum).Sum
    $report.Add("stage_$($asset.Label)_files=$($stageFiles.Count)")
    $report.Add("stage_$($asset.Label)_bytes=$stageBytes")
    $zipPath = Join-Path $outDir $asset.Name
    if (-not $SkipZip) {
        Remove-Generated $zipPath $outDir
        Push-Location $asset.Parent
        try { & $tar -a -c -f $zipPath $asset.Entry } finally { Pop-Location }
        if ($LASTEXITCODE -ne 0) { throw "tar.exe failed to create $zipPath (exit $LASTEXITCODE)" }
        $zipInfo = Get-Item -LiteralPath $zipPath
        $sha = Sha256 $zipPath
        $shaLines.Add("$sha  $($asset.Name)")
        $report.Add("asset_$($asset.Label)=$($asset.Name)")
        $report.Add("asset_$($asset.Label)_bytes=$($zipInfo.Length)")
        $report.Add("asset_$($asset.Label)_gib=$([math]::Round($zipInfo.Length / 1GB, 3))")
        $report.Add("asset_$($asset.Label)_sha256=$sha")
    }
    $report.Add("$($asset.Label)_files=$($stageFiles.Count)")
    $report.Add("$($asset.Label)_bytes=$stageBytes")
}
if (-not $SkipZip) {
    # Public releases must never carry a voices archive. If an older run left
    # one in dist, move it out of the public folder before writing checksums.
    $legacyVoicesZip = Join-Path $outDir "$Base-voices.zip"
    if (Test-Path -LiteralPath $legacyVoicesZip -PathType Leaf) {
        $legacyArchiveDir = Join-Path $repoRoot ".tools\archive\legacy_voices"
        New-Item -ItemType Directory -Path $legacyArchiveDir -Force | Out-Null
        $legacyTarget = Join-Path $legacyArchiveDir ("$Base-voices.zip." + (Get-Date -Format 'yyyyMMdd-HHmmss') + ".archived")
        Move-Item -LiteralPath $legacyVoicesZip -Destination $legacyTarget
        $report.Add("archived_legacy_voices=$legacyTarget")
    }
    $sumsPath = Join-Path $outDir "$Base-SHA256SUMS.txt"
    Write-Utf8 $sumsPath (($shaLines -join $NL) + $NL)
    $report.Add("sha256sums=$sumsPath")
}
$report.Add("staging_root=$stageRoot")
$report | ForEach-Object { Write-Host $_ }
Write-Output "PACKAGE_PANDA_RELEASE_COMPLETE"

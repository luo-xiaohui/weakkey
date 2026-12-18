param(
    [string]$QtRoot = $env:QT_ROOT_DIR,
    [switch]$CaptureShots
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$root = Split-Path -Parent $PSScriptRoot
$preset = 'windows-msvc-release'
$build = Join-Path $root "build\$preset"
$out = Join-Path $root 'build\artifacts'
$work = Join-Path $build ([guid]::NewGuid().ToString('N'))
$stage = Join-Path $work 'package'
$isolated = Join-Path $work '中文 路径验收'
$version = (Get-Content -LiteralPath "$root\VERSION" -Raw -Encoding UTF8).Trim()
if ($version -notmatch '^\d+\.\d+\.\d+$') { throw 'Invalid VERSION' }
$name = "WeakKey-$version-windows-x64"

function Invoke-Checked([string]$Command, [string[]]$Arguments) {
    & $Command @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Command failed ($LASTEXITCODE): $Arguments" }
}

function Invoke-Isolated([string]$Arguments) {
    $info = [Diagnostics.ProcessStartInfo]::new()
    $info.FileName = Join-Path $isolated 'WeakKey.exe'
    $info.WorkingDirectory = $isolated
    $info.UseShellExecute = $false
    $info.RedirectStandardError = $true
    $info.StandardErrorEncoding = [Text.Encoding]::UTF8
    $info.Arguments = $Arguments
    foreach ($key in @($info.EnvironmentVariables.Keys)) {
        if ($key -match '^(QT|QML|CMAKE_|VCINSTALLDIR|VSINSTALLDIR|VCTools|INCLUDE$|LIB$|LIBPATH$)') {
            $info.EnvironmentVariables.Remove($key)
        }
    }
    $info.EnvironmentVariables['PATH'] = "$env:SystemRoot\System32;$env:SystemRoot"
    Write-Host "Isolated native run: $($info.FileName) $Arguments"
    $process = [Diagnostics.Process]::Start($info)
    try {
        $stderrTask = $process.StandardError.ReadToEndAsync()
        if (-not $process.WaitForExit(60000)) {
            $process.Kill()
            throw 'WeakKey timed out'
        }
        $stderr = $stderrTask.GetAwaiter().GetResult()
        if ($process.ExitCode -ne 0) { throw "WeakKey failed: $($process.ExitCode)`n$stderr" }
    } finally {
        $process.Dispose()
    }
}

New-Item -ItemType Directory -Force -Path $out, $work | Out-Null
Push-Location $root
$oldPath = $env:PATH
Start-Transcript -Path "$out\windows-build.log" -Force | Out-Null
try {
    if (-not $QtRoot) { $QtRoot = $env:QTDIR }
    if (-not $QtRoot) {
        $deploy = Get-Command windeployqt.exe -ErrorAction SilentlyContinue
        if ($deploy) { $QtRoot = Split-Path -Parent (Split-Path -Parent $deploy.Source) }
        else { $QtRoot = 'C:\Qt\6.8.3\msvc2022_64' }
    }
    $deployQt = Join-Path $QtRoot 'bin\windeployqt.exe'
    if (-not (Test-Path -LiteralPath $deployQt)) { throw 'Specify -QtRoot pointing to the Qt MSVC x64 directory.' }
    $env:PATH = "$QtRoot\bin;$env:PATH"
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $vs = & $vswhere -latest -products '*' -version '[17,18)' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    $configure = @('--preset', $preset, "-DCMAKE_PREFIX_PATH=$QtRoot")
    if (-not $vs) {
        $vs = & $vswhere -latest -products '*' -version '[18,19)' -requires Microsoft.VisualStudio.Component.VC.14.44.17.14.x86.x64 -property installationPath
        if (-not $vs) { throw 'Install the MSVC 2022 v143 x64 toolset and Windows SDK.' }
        $configure += @('-G', 'Visual Studio 18 2026', '-T', 'v143')
    }
    Invoke-Checked cmake $configure
    Invoke-Checked cmake @('--build', $build, '--config', 'Release', '--parallel')
    Invoke-Checked ctest @('--test-dir', $build, '-C', 'Release', '--output-on-failure', '--no-tests=error', '--output-log', "$out\ctest.log")
    Invoke-Checked cmake @('--install', $build, '--config', 'Release', '--prefix', $stage)
    Invoke-Checked $deployQt @('--release', '--no-compiler-runtime', '--no-opengl-sw',
                               '--no-system-d3d-compiler', '--no-system-dxc-compiler', '--no-translations', "$stage\WeakKey.exe")
    "[Paths]`r`nPrefix=.`r`nPlugins=." | Set-Content "$stage\qt.conf" -Encoding ASCII

    # Some Qt kits deploy network plugins even for a Widgets-only executable.
    foreach ($entry in 'Qt6Network.dll', 'tls', 'networkinformation', 'generic') {
        $path = Join-Path $stage $entry
        if (Test-Path -LiteralPath $path) { Remove-Item -LiteralPath $path -Recurse -Force }
    }

    $crt = Get-ChildItem -Path "$vs\VC\Redist\MSVC\*\x64\Microsoft.VC*.CRT" -Directory |
        Sort-Object FullName -Descending | Select-Object -First 1
    if (-not $crt) { throw 'Missing redistributable MSVC x64 CRT directory.' }
    Copy-Item "$($crt.FullName)\*.dll" -Destination $stage -Force
    $forbidden = @('Qt6Network.dll','vc_redist.x64.exe','opengl32sw.dll','D3Dcompiler_47.dll','dxcompiler.dll','dxil.dll')
    foreach ($file in Get-ChildItem -LiteralPath $stage -File -Recurse -Force) {
        if ($file.Name -in $forbidden) { throw "Unexpected package dependency: $($file.FullName)" }
    }
    foreach ($file in 'WeakKey.exe','Qt6Core.dll','Qt6Gui.dll','Qt6Widgets.dll','platforms\qwindows.dll','msvcp140.dll','vcruntime140.dll') {
        if (-not (Test-Path -LiteralPath "$stage\$file" -PathType Leaf)) { throw "Missing package dependency: $file" }
    }
    if ((Get-Item "$stage\WeakKey.exe").VersionInfo.ProductVersion -ne $version) { throw 'Unexpected executable version.' }
    Copy-Item -LiteralPath "$root\LICENSE", "$root\THIRD_PARTY_NOTICES.md", "$root\licenses" -Destination $stage -Recurse
    if ((Get-Item -LiteralPath "$stage\licenses\Qt-Third-Party.txt").Length -le 0) {
        throw 'Missing Qt third-party notices.'
    }
    "WeakKey $version`r`nWindows x64 | MSVC 2022 | Release" | Set-Content "$stage\VERSION.txt" -Encoding UTF8
    @"
WeakKey $version (Windows x64)

Extract the entire ZIP and run WeakKey.exe. Keep all DLLs and subfolders together.
Your practice history stays on this PC in %LOCALAPPDATA%\WeakKey\WeakKey\weakkey.sqlite3.
On first launch, WeakKey automatically migrates the previous WeakKeyNative database
when the new database is absent. Keep a full JSON backup before upgrading or moving
to another computer. Check the database path and imported sessions in the app.

请完整解压 ZIP 后运行 WeakKey.exe，保留同目录下的 DLL 和子文件夹。
练习数据保存在 %LOCALAPPDATA%\WeakKey\WeakKey\weakkey.sqlite3。
首次启动时，如果新数据库尚未创建，WeakKey 会自动迁移旧版 WeakKeyNative 的数据库。
升级或换电脑前，请先导出完整 JSON 备份。启动后请核对数据库路径和练习记录。
"@ | Set-Content "$stage\README-Windows.txt" -Encoding UTF8

    $zip = Join-Path $work "$name.zip"
    Compress-Archive -Path "$stage\*" -DestinationPath $zip
    Expand-Archive -LiteralPath $zip -DestinationPath $isolated
    if ($CaptureShots) {
        Copy-Item -LiteralPath "$root\tests\fixtures\synthetic_regression.json" -Destination "$isolated\合成回归.json"
    }
    foreach ($lang in 'en', 'zh-CN') {
        $short = $lang.Split('-')[0]
        $database = "练习 数据\$short.sqlite3"
        $options = '--lang {0} --db "{1}"' -f $lang, $database
        Invoke-Isolated "$options --smoke-test"
        if ((Get-Item -LiteralPath "$isolated\$database").Length -eq 0) { throw "Empty database for $lang" }
        if (-not $CaptureShots) { continue }

        Invoke-Isolated ($options + ' --import "合成回归.json" --capture-shots "' + $short + '"')
        $images = @(Get-ChildItem -LiteralPath "$isolated\$short" -Filter '*.png' -File)
        if ($images.Count -lt 10) { throw "Expected at least 10 screenshots for $lang, found $($images.Count)." }
        foreach ($image in $images) {
            $bytes = [IO.File]::ReadAllBytes($image.FullName)
            if ($bytes.Length -lt 33 -or [BitConverter]::ToString($bytes, 0, 8) -ne '89-50-4E-47-0D-0A-1A-0A') {
                throw "Invalid screenshot: $($image.Name)"
            }
            Write-Host "$lang $($image.Name): $($image.Length) bytes"
        }
        $dest = Join-Path $out "screenshots\$short"
        if (Test-Path -LiteralPath $dest) { Remove-Item -LiteralPath $dest -Recurse -Force }
        New-Item -ItemType Directory -Force -Path $dest | Out-Null
        $images | Copy-Item -Destination $dest
    }
    $hash = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash.ToLowerInvariant()
    Move-Item -LiteralPath $zip -Destination "$out\$name.zip" -Force
    "$hash  $name.zip" | Set-Content "$out\$name.zip.sha256" -Encoding ASCII
    Write-Host "Verified: $out\$name.zip (SHA-256: $hash)"
} finally {
    $env:PATH = $oldPath
    Stop-Transcript | Out-Null
    Pop-Location
    Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
}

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
$version = '1.1.0'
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
                               '--no-system-d3d-compiler', '--no-translations', "$stage\WeakKey.exe")
    "[Paths]`r`nPrefix=.`r`nPlugins=." | Set-Content "$stage\qt.conf" -Encoding ASCII

    $crt = Get-ChildItem -Path "$vs\VC\Redist\MSVC\*\x64\Microsoft.VC*.CRT" -Directory |
        Sort-Object FullName -Descending | Select-Object -First 1
    if (-not $crt) { throw 'Missing redistributable MSVC x64 CRT directory.' }
    Copy-Item "$($crt.FullName)\*.dll" -Destination $stage -Force
    foreach ($file in 'vc_redist.x64.exe','opengl32sw.dll','D3Dcompiler_47.dll') {
        if (Test-Path -LiteralPath "$stage\$file") { throw "Unexpected package dependency: $file" }
    }
    foreach ($file in 'WeakKey.exe','Qt6Core.dll','Qt6Gui.dll','Qt6Widgets.dll','platforms\qwindows.dll','msvcp140.dll','vcruntime140.dll') {
        if (-not (Test-Path -LiteralPath "$stage\$file" -PathType Leaf)) { throw "Missing package dependency: $file" }
    }
    if ((Get-Item "$stage\WeakKey.exe").VersionInfo.ProductVersion -ne $version) { throw 'Unexpected executable version.' }
    "WeakKey Native $version`r`nWindows x64 | MSVC 2022 | Release" | Set-Content "$stage\VERSION.txt" -Encoding UTF8
    @"
WeakKey $version（Windows x64）
完整解压后，双击 WeakKey.exe 即可使用。请保留同目录的 DLL 和子文件夹。
练习数据默认保存在 %LOCALAPPDATA%\WeakKeyNative\WeakKey\weakkey.sqlite3。数据库实际位置可在「导出 / 导入」窗口查看。
换电脑前请在“导出 / 导入”中导出完整备份 JSON，再在新电脑导入。
"@ | Set-Content "$stage\使用说明.txt" -Encoding UTF8

    $zip = Join-Path $work "$name.zip"
    Compress-Archive -Path "$stage\*" -DestinationPath $zip
    Expand-Archive -LiteralPath $zip -DestinationPath $isolated
    Invoke-Isolated '--db "练习 数据\记录.sqlite3" --smoke-test'
    if (-not (Test-Path -LiteralPath "$isolated\练习 数据\记录.sqlite3")) { throw 'Missing UTF-8 database.' }
    if ($CaptureShots) {
        Copy-Item -LiteralPath "$root\tests\fixtures\synthetic_regression.json" -Destination "$isolated\合成回归.json"
        Invoke-Isolated '--db "练习 数据\记录.sqlite3" --import "合成回归.json" --capture-shots "原生 截图"'
        $images = @(Get-ChildItem -LiteralPath "$isolated\原生 截图" -Filter '*.png' -File)
        if ($images.Count -ne 10) { throw "Expected 10 screenshots, found $($images.Count)." }
        foreach ($image in $images) {
            $bytes = [IO.File]::ReadAllBytes($image.FullName)
            if ($bytes.Length -lt 33 -or [BitConverter]::ToString($bytes, 0, 8) -ne '89-50-4E-47-0D-0A-1A-0A') {
                throw "Invalid screenshot: $($image.Name)"
            }
            Write-Host "$($image.Name): $($image.Length) bytes"
        }
        New-Item -ItemType Directory -Force -Path "$out\screenshots" | Out-Null
        $images | Copy-Item -Destination "$out\screenshots" -Force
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

param(
    [string]$OutRoot = "..\..\release"
)

$ErrorActionPreference = "Stop"
$projDir = Split-Path -Parent $MyInvocation.MyCommand.Path
Set-Location $projDir

# 自动定位 VS 2022 工具链（普通 PowerShell 也可直接运行）
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue) -and (Test-Path $vswhere)) {
    $vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | Select-Object -First 1
    if ($vsPath) {
        $vcvars = Join-Path $vsPath "VC\Auxiliary\Build\vcvars64.bat"
        $cmakeDir = Join-Path $vsPath "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin"
        $ninjaDir = Join-Path $vsPath "Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja"
        if (Test-Path $vcvars) {
            Write-Host "==> Importing VS 2022 x64 toolchain..." -ForegroundColor Cyan
            $envLines = cmd /c "`"$vcvars`" >nul && set"
            foreach ($line in $envLines) {
                if ($line -match "^([^=]+)=(.*)$") {
                    Set-Item -Path "Env:$($matches[1])" -Value $matches[2]
                }
            }
            $env:PATH = "$cmakeDir;$ninjaDir;$env:PATH"
        }
    }
}

Write-Host "==> Configuring & Building Release (Static CRT /MT)..." -ForegroundColor Cyan
cmake --preset x64-release
# 中文环境 VS + Ninja 下 /showIncludes 编码差异可能漏检头文件依赖，强制 clean-first 避免旧 .obj ABI 不匹配
cmake --build out\build\x64-release --clean-first --parallel
ctest --test-dir out\build\x64-release --output-on-failure

$relOut = [System.IO.Path]::GetFullPath((Join-Path $projDir $OutRoot))
New-Item -ItemType Directory -Force -Path $relOut | Out-Null

$buildDir = Join-Path $projDir "out\build\x64-release"
$setupSrc = Join-Path $buildDir "StoryGraphStudio_Setup_v0.2.3_x64.exe"
$setupDst = Join-Path $relOut "StoryGraphStudio_Setup_v0.2.3_x64.exe"
Copy-Item -Force $setupSrc $setupDst

$zipDst = Join-Path $relOut "StoryGraphStudio_v0.2.3_x64_Portable.zip"
python -c @"
import os, zipfile

build_dir = r'$buildDir'
zip_path = r'$zipDst'
root_files = [
    'StoryGraphStudio.exe',
    'WebView2Loader.dll',
    'README.md',
]
with zipfile.ZipFile(zip_path, 'w', compression=zipfile.ZIP_DEFLATED, compresslevel=9) as z:
    for rel in root_files:
        full = os.path.join(build_dir, rel)
        z.write(full, os.path.join('StoryGraphStudio', rel))
    ui_dir = os.path.join(build_dir, 'ui')
    for cur_root, _, filenames in os.walk(ui_dir):
        for fn in sorted(filenames):
            full = os.path.join(cur_root, fn)
            rel_ui = os.path.relpath(full, build_dir)
            z.write(full, os.path.join('StoryGraphStudio', rel_ui))
print(f'Created portable zip: {zip_path} ({os.path.getsize(zip_path)} bytes)')
"@

Write-Host "==> Packaging complete!" -ForegroundColor Green
Write-Host "    Setup Installer : $setupDst" -ForegroundColor Green
Write-Host "    Portable Archive: $zipDst" -ForegroundColor Green

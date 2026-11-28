param(
    [string]$BuildDir = "out\build\x64-release",
    [string]$Config = "Release"
)

$ErrorActionPreference = "Stop"
Write-Host "==> Configuring StoryGraph Studio ($Config)..." -ForegroundColor Cyan

cmake -S . -B $BuildDir -DCMAKE_BUILD_TYPE="$Config"
cmake --build $BuildDir --config $Config --parallel
ctest --test-dir $BuildDir -C $Config --output-on-failure

Write-Host "==> Build & tests completed!" -ForegroundColor Green

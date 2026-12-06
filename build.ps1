$ErrorActionPreference = "Stop"

$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$dist = Join-Path $root "dist"
New-Item -ItemType Directory -Force -Path $dist | Out-Null

$gpp = "C:\msys64\ucrt64\bin\g++.exe"
$commonFlags = @("-std=c++17", "-O2", "-Wall", "-Wextra", "-Wno-cast-function-type", "-DUNICODE", "-D_UNICODE")

Write-Host "[1/4] Building pacelock_hook64.dll..."
& $gpp @commonFlags -shared `
    "$root\hook_dll\main.cpp" `
    "$root\hook_dll\dxgi_hook.cpp" `
    "$root\hook_dll\x64_hook.cpp" `
    "$root\hook_dll\frame_pacer.cpp" `
    -o "$dist\pacelock_hook64.dll" `
    -ld3d11 -ldxgi -lwinmm -luser32 -static-libgcc -static-libstdc++
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "[2/4] Building pacelock.exe..."
& $gpp @commonFlags -mwindows -municode `
    "$root\tray_app\tray_main.cpp" `
    "$root\tray_app\injector.cpp" `
    "$root\tray_app\gui_window.cpp" `
    -o "$dist\pacelock.exe" `
    -lshell32 -luser32 -lgdi32 -ldwmapi -lpsapi -static-libgcc -static-libstdc++
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "[3/4] Building test_frame_pacer.exe..."
& $gpp @commonFlags `
    "$root\tests\test_frame_pacer.cpp" `
    "$root\hook_dll\frame_pacer.cpp" `
    "$root\hook_dll\x64_hook.cpp" `
    -o "$dist\test_frame_pacer.exe" `
    -lwinmm -static-libgcc -static-libstdc++
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "[4/4] Building dx11_test_window.exe..."
& $gpp @commonFlags `
    "$root\tests\dx11_test_window.cpp" `
    -o "$dist\dx11_test_window.exe" `
    -ld3d11 -ldxgi -luser32 -static-libgcc -static-libstdc++
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "Build complete! Output in $dist"

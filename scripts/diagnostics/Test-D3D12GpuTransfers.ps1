[CmdletBinding()]
param([string]$BuildDirectory = 'build-native-d3d12/check', [int]$Parallel = 4)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path
Push-Location $repo
try {
    $build = [IO.Path]::GetFullPath((Join-Path $repo $BuildDirectory))
    New-Item -ItemType Directory -Force -Path $build | Out-Null
    $cmake = (Get-Command cmake.exe -ErrorAction Stop).Source
    $ctest = Join-Path (Split-Path $cmake) 'ctest.exe'
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
    $vcvars = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -find 'VC/Auxiliary/Build/vcvars64.bat' | Select-Object -First 1
    if (-not $vcvars) { throw 'Visual C++ x64 toolchain not found' }
    $targets = 'd3d12_transfer_compute_test d3d12_resolution_scale_test d3d12_msaa_depth_alias_test d3d12_gpu_presenter_test d3d12_blit_query_test d3d12_guest_pages_test d3d12_texel_conversion_test d3d12_guest_upload_test d3d12_memory_blit_test d3d12_resident_transfer_test d3d12_deferred_blit_test'
    $pattern = '^d3d12_(transfer_compute|resolution_scale|msaa_depth_alias|gpu_presenter|blit_query|guest_pages|texel_conversion|guest_upload|memory_blit|resident_transfer|deferred_blit)$'
    $commandFile = Join-Path $build 'run-gpu-transfers.cmd'
    $commands = @"
@echo off
set "ERRORLEVEL="
chcp 65001 >nul
call "$vcvars" >nul
if errorlevel 1 exit /b 1
"$cmake" -S "$repo/uwp/d3d12-check" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release
if errorlevel 1 exit /b 1
"$cmake" --build "$build" --target $targets --parallel $Parallel
if errorlevel 1 exit /b 1
"$ctest" --test-dir "$build" -R "$pattern" --output-on-failure --output-junit "$build/gpu-transfer-tests.xml"
exit /b %errorlevel%
"@
    [IO.File]::WriteAllText($commandFile, $commands, (New-Object Text.UTF8Encoding $false))
    $log = Join-Path $build 'gpu-transfer-tests.log'
    & $env:ComSpec /d /c "`"$commandFile`"" > $log 2>&1
    $code = $LASTEXITCODE
    [ordered]@{ result = $(if ($code -eq 0) {'PASS'} else {'FAIL'}); exit_code = $code; log = $log; report = "$build/gpu-transfer-tests.xml"; scope = 'PC GPU components; no games, input automation or package installation'; } | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $build 'gpu-transfer-tests.json') -Encoding utf8
    Get-Content -LiteralPath $log -Tail 28
    if ($code -ne 0) { throw "GPU transfer regression failed: $log" }
} finally { Pop-Location }

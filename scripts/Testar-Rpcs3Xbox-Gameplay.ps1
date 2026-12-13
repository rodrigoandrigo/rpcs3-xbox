#Requires -Version 5.1
param(
    [Parameter(Mandatory)][string]$FirmwarePath,
    [Parameter(Mandatory)][string]$GamePackagePath,
    [string]$LicensePath,
    [Parameter(Mandatory)][string]$RuntimePackagePath,
    [string]$BuildDirectory,
    [string]$OutputDirectory,
    [string]$InputScript,
    [string]$ReuseRun,
    [string]$WarmCacheRun,
    [string]$AssetCache,
    [string]$PatchFile,
    [string]$PatchConfig,
    [switch]$ColdSpuCache,
    [ValidateRange(15,7200)][int]$Seconds = 180,
    [ValidateRange(15,7200)][int]$StartupSeconds = 600,
    [string]$Python = 'python',
    [switch]$SkipBuild,
    [switch]$DumpShaders
)
$ErrorActionPreference = 'Stop'
$repo = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
if (!$BuildDirectory) { $BuildDirectory = Join-Path $repo 'build-native-d3d12\core' }
if (!$OutputDirectory) { $OutputDirectory = Join-Path $repo 'build-native-d3d12\gameplay' }
$buildRoot = (Resolve-Path -LiteralPath $BuildDirectory).Path
$arguments = @((Join-Path $PSScriptRoot 'diagnostics\gameplay.py'),
    '--firmware', (Resolve-Path -LiteralPath $FirmwarePath).Path,
    '--package', (Resolve-Path -LiteralPath $GamePackagePath).Path,
    '--runtime', (Resolve-Path -LiteralPath $RuntimePackagePath).Path,
    '--executable', (Join-Path $buildRoot 'bin\rpcs3_uwp_gameplay.exe'),
    '--output', [IO.Path]::GetFullPath($OutputDirectory), '--seconds', "$Seconds", '--startup-seconds', "$StartupSeconds")
if (!$SkipBuild) {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (!$vs) { throw 'Visual Studio C++ x64 was not found' }
    $cmake = (Get-Command cmake.exe -ErrorAction Stop).Source
    $vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
    if (($vcvars + $cmake + $buildRoot) -match '[%\r\n]') { throw 'Unsupported character in build path' }
    $command = Join-Path $buildRoot ('build-gameplay-' + [guid]::NewGuid().ToString('N') + '.cmd')
    @"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
"$cmake" --build "$buildRoot" --target rpcs3_uwp_gameplay --parallel 4
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $command -Encoding ASCII
    $arguments += @('--build-command', $command)
}
if ($InputScript) { $arguments += @('--input-script', (Resolve-Path -LiteralPath $InputScript).Path) }
if ($LicensePath) { $arguments += @('--license', (Resolve-Path -LiteralPath $LicensePath).Path) }
if ($ReuseRun) { $arguments += @('--reuse-run', (Resolve-Path -LiteralPath $ReuseRun).Path) }
if ($WarmCacheRun) { $arguments += @('--warm-cache-run', (Resolve-Path -LiteralPath $WarmCacheRun).Path) }
if ($AssetCache) { $arguments += @('--asset-cache', [IO.Path]::GetFullPath($AssetCache)) }
if ([bool]$PatchFile -ne [bool]$PatchConfig) { throw 'Specify PatchFile and PatchConfig together' }
if ($PatchFile) { $arguments += @('--patch-file', (Resolve-Path -LiteralPath $PatchFile).Path, '--patch-config', (Resolve-Path -LiteralPath $PatchConfig).Path) }
if ($ColdSpuCache) { $arguments += '--cold-spu-cache' }
if ($DumpShaders) { $arguments += '--dump-shaders' }
& $Python @arguments
exit $LASTEXITCODE

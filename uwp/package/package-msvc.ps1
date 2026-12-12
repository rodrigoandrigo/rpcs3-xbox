#Requires -Version 5.1
param(
    [Parameter(Mandatory)][string]$BuildDirectory,
    [Parameter(Mandatory)][string]$OutputPath,
    [Parameter(Mandatory)][string]$CertificatePath,
    [Security.SecureString]$CertificatePassword = (New-Object Security.SecureString),
    [string]$CrtDirectory,
    [string]$UwpCrtPackage,
    [Parameter(Mandatory)][string]$WinUiNuget,
    [string]$VulkanRuntimeDirectory,
    [string]$Python = 'python'
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

function Invoke-Checked([string]$Program, [string[]]$Arguments) {
    & $Program @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Program failed with exit code $LASTEXITCODE" }
}

$sourceRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
$buildRoot = (Resolve-Path -LiteralPath $BuildDirectory).Path
$certificate = (Resolve-Path -LiteralPath $CertificatePath).Path
$output = [IO.Path]::GetFullPath($OutputPath)
if (Test-Path -LiteralPath $output) { throw "Output already exists: $output" }
$publicCertificate = [IO.Path]::ChangeExtension($output, '.cer')
if (Test-Path -LiteralPath $publicCertificate) { throw "Output already exists: $publicCertificate" }
$outputDirectory = Split-Path -Parent $output
New-Item -ItemType Directory -Force -Path $outputDirectory | Out-Null

$sdkBin = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin" -Directory |
    Where-Object { Test-Path -LiteralPath (Join-Path $_.FullName 'x64\makeappx.exe') } |
    Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
if (!$sdkBin) { throw 'Windows SDK packaging tools were not found' }
$makeAppx = Join-Path $sdkBin.FullName 'x64\makeappx.exe'
$signTool = Join-Path $sdkBin.FullName 'x64\signtool.exe'
$redist = "${env:ProgramFiles(x86)}\Windows Kits\10\Redist\D3D\x64"

$exe = @('bin\rpcs3_uwp.exe', 'uwp\rpcs3_uwp.exe', 'bin\Release\rpcs3_uwp.exe') |
    ForEach-Object { Join-Path $buildRoot $_ } | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
if (!$exe) { throw 'The completed rpcs3_uwp.exe was not found' }
Invoke-Checked $Python @((Join-Path $sourceRoot 'scripts\diagnostics\audit_build_dependencies.py'), '--build', $buildRoot)
# A fresh staging folder avoids deleting previous build artifacts.
$layout = Join-Path $buildRoot ('msix-layout-' + [guid]::NewGuid().ToString('N'))
if (!$layout.StartsWith($buildRoot + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) {
    throw 'Staging path is outside the build directory'
}
Invoke-Checked $Python @((Join-Path $PSScriptRoot 'make_layout.py'), $exe, $sourceRoot, $layout)
$pfx = Get-PfxData -FilePath $certificate -Password $CertificatePassword
$signer = $pfx.EndEntityCertificates | Where-Object HasPrivateKey | Select-Object -First 1
if (!$signer) { throw 'The PFX does not contain a signing key' }
[xml]$manifest = Get-Content -LiteralPath (Join-Path $layout 'AppxManifest.xml') -Raw
$manifest.Package.Identity.SetAttribute('Publisher', $signer.Subject)
$manifest.Save((Join-Path $layout 'AppxManifest.xml'))

if ($UwpCrtPackage) {
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $runtimeZip = [IO.Compression.ZipFile]::OpenRead((Resolve-Path -LiteralPath $UwpCrtPackage).Path)
    try {
        foreach ($entry in $runtimeZip.Entries) {
            if ($entry.Name.EndsWith('.dll', [StringComparison]::OrdinalIgnoreCase)) {
                [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, (Join-Path $layout $entry.Name))
            }
        }
    } finally { $runtimeZip.Dispose() }
} elseif ($CrtDirectory) {
    foreach ($runtime in Get-ChildItem -LiteralPath $CrtDirectory -Filter '*.dll' -File) {
        Copy-Item -LiteralPath $runtime.FullName -Destination $layout
    }
} else {
    throw 'Specify the UWP CRT framework Appx with -UwpCrtPackage or an App CRT DLL directory with -CrtDirectory'
}
Copy-Item -LiteralPath (Join-Path $redist 'd3dcompiler_47.dll') -Destination $layout
$vulkanEnabled = Select-String -LiteralPath (Join-Path $buildRoot 'CMakeCache.txt') -Pattern '^USE_VULKAN:BOOL=ON$' -Quiet
if ($vulkanEnabled) {
    if (!$VulkanRuntimeDirectory) { throw 'A Vulkan build requires -VulkanRuntimeDirectory (UWP Dozen, DXC and licenses)' }
    foreach ($runtimeFile in @('vulkan_dzn.dll', 'dxcompiler.dll', 'dxil.dll', 'Mesa-LICENSE.rst', 'Mesa-MIT-LICENSE.txt', 'DXC-LICENSE.txt')) {
        Copy-Item -LiteralPath (Join-Path $VulkanRuntimeDirectory $runtimeFile) -Destination $layout
    }
}
Invoke-Checked $Python @((Join-Path $PSScriptRoot 'embed_winui.py'), $layout,
    (Resolve-Path -LiteralPath $WinUiNuget).Path, (Join-Path $sdkBin.FullName 'x64\makepri.exe'))

Invoke-Checked $Python @((Join-Path $PSScriptRoot 'audit_layout.py'), $layout)
Invoke-Checked $makeAppx @('pack', '/d', $layout, '/p', $output, '/o')
$signArguments = @('sign', '/fd', 'SHA256', '/f', $certificate)
if ($CertificatePassword.Length) {
    $passwordPointer = [Runtime.InteropServices.Marshal]::SecureStringToBSTR($CertificatePassword)
    try { $signArguments += @('/p', [Runtime.InteropServices.Marshal]::PtrToStringBSTR($passwordPointer)) }
    finally { [Runtime.InteropServices.Marshal]::ZeroFreeBSTR($passwordPointer) }
}
try { Invoke-Checked $signTool ($signArguments + @($output)) }
finally { $signArguments = $null }

# Verify the cryptographic signature without installing/trusting the certificate.
Add-Type -AssemblyName System.IO.Compression.FileSystem
try { Add-Type -AssemblyName System.Security.Cryptography.Pkcs }
catch { Add-Type -AssemblyName System.Security }
$zip = [IO.Compression.ZipFile]::OpenRead($output)
try {
    $entry = $zip.GetEntry('AppxSignature.p7x')
    if (!$entry) { throw 'Signed package is missing AppxSignature.p7x' }
    $stream = $entry.Open()
    $buffer = New-Object IO.MemoryStream
    try { $stream.CopyTo($buffer); $signature = $buffer.ToArray() }
    finally { $stream.Dispose(); $buffer.Dispose() }
    if ([Text.Encoding]::ASCII.GetString($signature, 0, 4) -ne 'PKCX') { throw 'Invalid MSIX signature header' }
    $cms = New-Object Security.Cryptography.Pkcs.SignedCms
    $cms.Decode([byte[]]$signature[4..($signature.Length - 1)])
    $cms.CheckSignature($true)
    if ($cms.SignerInfos[0].Certificate.Thumbprint -ne $signer.Thumbprint) { throw 'Signing certificate mismatch' }
} finally { $zip.Dispose() }
[IO.File]::WriteAllBytes($publicCertificate, $signer.Export([Security.Cryptography.X509Certificates.X509ContentType]::Cert))
$hash = Get-FileHash -LiteralPath $output -Algorithm SHA256
Write-Host "MSIX_SIGNED_PASS: $output"
Write-Host "Public certificate: $publicCertificate"
Write-Host "SHA256: $($hash.Hash)"

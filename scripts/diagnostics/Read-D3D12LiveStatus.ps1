param([Parameter(Mandatory=$true)][string]$Run)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path -LiteralPath $Run).Path
$summary = Get-Content -LiteralPath (Join-Path $root 'summary.json') -Raw | ConvertFrom-Json
if ($summary.installed_msix -ne $false -or -not (Test-Path -LiteralPath (Join-Path $root 'runtime/rpcs3_uwp_gameplay.exe'))) {
    throw 'Expected a standalone isolated gameplay diagnostic run'
}
$result = [ordered]@{run=$root}
$samples = Join-Path $root 'user/samples.csv'
if (Test-Path -LiteralPath $samples) { $result.sample = Get-Content -LiteralPath $samples -Tail 1 }
$path = Join-Path $root 'user/rpcs3/RPCS3.log'
if (Test-Path -LiteralPath $path) {
    $stream = [IO.FileStream]::new($path,[IO.FileMode]::Open,[IO.FileAccess]::Read,([IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete))
    try {
        $null = $stream.Seek([Math]::Max(0,$stream.Length-1048576),[IO.SeekOrigin]::Begin)
        $reader = [IO.StreamReader]::new($stream)
        $lines = $reader.ReadToEnd() -split "`n"
        $result.amortized_work = $lines | Where-Object {$_ -match 'D3D12 amortized work:'} | Select-Object -Last 1
        $line = $lines | Where-Object {$_ -match 'D3D12 diagnostic:.*"schema"' -and $_.TrimEnd().EndsWith('}')} | Select-Object -Last 1
        if ($line) {
            $status = $line.Substring($line.IndexOf('{"schema"')) | ConvertFrom-Json
            $result.graphics = $status.graphics | Select-Object diagnosis,produced,presented,gpu_host_frames,cpu_frame_readbacks,surface_readback_bytes,occlusion_segments,occlusion_results,occlusion_waits,last_hresult,last_operation
        }
    } finally { $stream.Dispose() }
}
$failure = Join-Path $root 'user/failure.txt'
if (Test-Path -LiteralPath $failure) { $result.failure = Get-Content -LiteralPath $failure -Raw }
$result | ConvertTo-Json -Depth 5

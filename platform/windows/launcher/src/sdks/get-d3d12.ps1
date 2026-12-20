# Fetches Microsoft DirectX 12 Agility SDK 1.620.2 (D3D12Core.dll + d3d12SDKLayers.dll) directly
# from nuget.org, verifying pinned NuGet package & D3D12Core.dll SHA-256 hashes plus Microsoft
# Corporation Authenticode signatures before keeping.
# Default destination: %LOCALAPPDATA%\GoldSrcReborn\D3D12 (outside the Git repo).
param(
    [string]$Version = '1.620.2',
    [string]$To = ''
)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
[Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12

$defaultRoot = if ($env:GSR_RUNTIME_HOME) {
    Join-Path $env:GSR_RUNTIME_HOME 'D3D12'
} elseif ($env:LOCALAPPDATA) {
    Join-Path $env:LOCALAPPDATA 'GoldSrcReborn\D3D12'
} else {
    Join-Path (Resolve-Path (Join-Path $PSScriptRoot '..')).Path 'D3D12'
}
$dir = if ($To) { $To } else { $defaultRoot }

$coreHash    = '70A6D47D335B4A15180544C01A35B84474522A369DC582D85FE057313A3AEAA0'
$packageHash = '70489669C2BBEAF318B62D72B0AC3E753D521387BFC848C9763791C4E920BFCC'
$url = "https://api.nuget.org/v3-flatcontainer/microsoft.direct3d.d3d12/$Version/microsoft.direct3d.d3d12.$Version.nupkg"

$target = Join-Path $dir 'D3D12Core.dll'
if ((Test-Path -LiteralPath $target) -and (Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash -eq $coreHash) {
    $sig = Get-AuthenticodeSignature -LiteralPath $target
    if ($sig.Status -eq 'Valid' -and $sig.SignerCertificate.Subject -like 'CN=Microsoft Corporation,*') {
        Write-Host "Microsoft Direct3D 12 Agility SDK $Version is already verified in $dir"
        exit 0
    }
}

Write-Host "Microsoft Direct3D 12 Agility SDK $Version from nuget.org (about 25 MB):"
New-Item -ItemType Directory -Force $dir | Out-Null
$part = Join-Path $dir "microsoft.direct3d.d3d12.$Version.nupkg.part"
try {
    if (Get-Command curl.exe -ErrorAction SilentlyContinue) {
        & curl.exe --proto '=https' --location --fail --silent --show-error --progress-bar --output $part $url
        if ($LASTEXITCODE -ne 0) { throw "could not get $url" }
    } else {
        Invoke-WebRequest -Uri $url -OutFile $part -UseBasicParsing -ErrorAction Stop
    }
    $hash = (Get-FileHash -LiteralPath $part -Algorithm SHA256).Hash
    if ($hash -ne $packageHash) { throw "NuGet package SHA-256 mismatch ($hash); not kept" }

    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $zip = [IO.Compression.ZipFile]::OpenRead($part)
    $dllPart = "$target.part"
    $layersTarget = Join-Path $dir 'd3d12SDKLayers.dll'
    $layersPart = "$layersTarget.part"
    try {
        $entry = $zip.Entries | Where-Object FullName -eq 'build/native/bin/x64/D3D12Core.dll'
        if (-not $entry) { throw 'package missing build/native/bin/x64/D3D12Core.dll' }
        [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $dllPart, $true)
        $layersEntry = $zip.Entries | Where-Object FullName -eq 'build/native/bin/x64/d3d12SDKLayers.dll'
        if ($layersEntry) { [IO.Compression.ZipFileExtensions]::ExtractToFile($layersEntry, $layersPart, $true) }
        $lic = $zip.Entries | Where-Object FullName -eq 'LICENSE.txt'
        if ($lic) { [IO.Compression.ZipFileExtensions]::ExtractToFile($lic, (Join-Path $dir 'microsoft-d3d12-license.txt'), $true) }
    } finally { $zip.Dispose() }

    $hash = (Get-FileHash -LiteralPath $dllPart -Algorithm SHA256).Hash
    if ($hash -ne $coreHash) { Remove-Item -LiteralPath $dllPart -Force; throw "D3D12Core.dll SHA-256 mismatch ($hash); not kept" }
    $sig = Get-AuthenticodeSignature -LiteralPath $dllPart
    if ($sig.Status -ne 'Valid' -or $sig.SignerCertificate.Subject -notlike 'CN=Microsoft Corporation,*') {
        Remove-Item -LiteralPath $dllPart -Force
        throw "D3D12Core.dll is not validly signed by Microsoft ($($sig.Status)); not kept"
    }
    Move-Item -LiteralPath $dllPart -Destination $target -Force

    if (Test-Path -LiteralPath $layersPart) {
        $lsig = Get-AuthenticodeSignature -LiteralPath $layersPart
        if ($lsig.Status -eq 'Valid' -and $lsig.SignerCertificate.Subject -like 'CN=Microsoft Corporation,*') {
            Move-Item -LiteralPath $layersPart -Destination $layersTarget -Force
        } else {
            Remove-Item -LiteralPath $layersPart -Force -ErrorAction SilentlyContinue
        }
    }
} finally {
    Remove-Item -LiteralPath $part -Force -ErrorAction SilentlyContinue
}
Write-Host ('  D3D12Core.dll  {0:N1} MB, signed by Microsoft Corporation' -f ((Get-Item -LiteralPath $target).Length / 1MB))
Write-Host "  installed in $dir"

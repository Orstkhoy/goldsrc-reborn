# Fetches AMD FidelityFX SDK v2.4.0 signed runtime DLLs directly from AMD's official GitHub repo
# (GPUOpen-LibrariesAndSDKs/FidelityFX-SDK):
#   - DX12: Upscaler (FSR 4.1.2 / 3.1.6 fallback), Frame Gen 4.0.2, Denoiser (Ray Regeneration 1.2.1), Loader
#   - Vulkan: Upscaler, Frame Gen, Loader
# Every DLL is verified against its pinned SHA-256 hash AND AMD Authenticode signature before keeping.
# Default destination: %LOCALAPPDATA%\GoldSrcReborn\amd-fidelityfx (outside the Git repo).
param(
    [string]$Tag = 'v2.4.0',
    [string]$To = '',
    [switch]$SkipSignatureCheck
)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
[Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12

$defaultRoot = if ($env:GSR_RUNTIME_HOME) {
    Join-Path $env:GSR_RUNTIME_HOME 'amd-fidelityfx'
} elseif ($env:LOCALAPPDATA) {
    Join-Path $env:LOCALAPPDATA 'GoldSrcReborn\amd-fidelityfx'
} else {
    Join-Path (Resolve-Path (Join-Path $PSScriptRoot '..')).Path 'amd-fidelityfx'
}
$bin = if ($To) { $To } else { $defaultRoot }
$base = "https://raw.githubusercontent.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/$Tag/Kits/FidelityFX"

# Effect DLLs are fetched and verified BEFORE the loader DLLs so loaders only land once providers are ready.
$files = [ordered]@{
    'amd_fidelityfx_framegeneration_dx12.dll' = 'E6843252F58B0341A0D80F6A20BC0D840643EE95BC48C22CAC08745344577BB6'
    'amd_fidelityfx_upscaler_dx12.dll'        = 'AAD4FCCCCB29084A655F9A4F9F613BD22C8C03FB4A0F8840148CC6543B4CCACE'
    'amd_fidelityfx_denoiser_dx12.dll'        = '4CA5182D5C8A855441E0C82673716E4776F9AFCFADFDB4225D2FC6113B0F853C'
    'amd_fidelityfx_loader_dx12.dll'          = 'E2191D3C0828BE45EB8AFFD4E3EC0378F2293ADC345B772A7170EDCF3B021ECB'
    'amd_fidelityfx_framegeneration_vk.dll'   = 'D002DABFF8C5E71EAA715FC99438CD4DC81230262A7897B16BC402EFEC3498B4'
    'amd_fidelityfx_upscaler_vk.dll'          = '4A7E895AF6E0B615D40A84D59EB8C2B1054AD91CDD0C739567940270D51BDAB7'
    'amd_fidelityfx_loader_vk.dll'            = '38A56A01FB3565C0757D9F5C1E4E69DE4B65E5F2E5769B323B200DC1F142BAB9'
}

function Assert-AmdSignature([string]$Path) {
    if ($SkipSignatureCheck) { return }
    $sig = Get-AuthenticodeSignature -LiteralPath $Path
    $who = if ($sig.SignerCertificate) { $sig.SignerCertificate.Subject } else { '' }
    if ($sig.Status -ne 'Valid' -or $who -notlike 'CN=Advanced Micro Devices,*') {
        throw "$(Split-Path $Path -Leaf) is not validly signed by Advanced Micro Devices ($($sig.Status)); not kept"
    }
}

function Get-File([string]$Url, [string]$Dest) {
    New-Item -ItemType Directory -Force (Split-Path $Dest) | Out-Null
    $part = "$Dest.part"
    if (Get-Command curl.exe -ErrorAction SilentlyContinue) {
        & curl.exe --proto '=https' --location --fail --silent --show-error --progress-bar --output $part $Url
        if ($LASTEXITCODE -ne 0) { Remove-Item $part -ErrorAction SilentlyContinue; throw "could not get $Url" }
    } else {
        Invoke-WebRequest -Uri $Url -OutFile $part -UseBasicParsing -ErrorAction Stop
    }
    $part
}

Write-Host "AMD FidelityFX SDK $Tag (DX12 + Vulkan FSR 4/3 + FG + Ray Regeneration) from github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK:"
New-Item -ItemType Directory -Force $bin | Out-Null

foreach ($name in $files.Keys) {
    $dest = Join-Path $bin $name
    if ((Test-Path -LiteralPath $dest) -and (Get-FileHash -LiteralPath $dest -Algorithm SHA256).Hash -eq $files[$name]) {
        try {
            Assert-AmdSignature $dest
            Write-Host "  $name already verified"
            continue
        } catch {
            Remove-Item -LiteralPath $dest -Force -ErrorAction SilentlyContinue
        }
    }
    $part = Get-File "$base/signedbin/$name" $dest
    $hash = (Get-FileHash -LiteralPath $part -Algorithm SHA256).Hash
    if ($hash -ne $files[$name]) {
        Remove-Item -LiteralPath $part -Force -ErrorAction SilentlyContinue
        throw "$name SHA-256 mismatch (got $hash, expected $($files[$name])); not kept"
    }
    try {
        Assert-AmdSignature $part
    } catch {
        Remove-Item -LiteralPath $part -Force -ErrorAction SilentlyContinue
        throw
    }
    Move-Item -LiteralPath $part -Destination $dest -Force
    $len = (Get-Item -LiteralPath $dest).Length
    Write-Host ("  {0}  {1}" -f $name, $(if ($len -ge 1MB) { '{0:N1} MB' -f ($len / 1MB) } else { '{0:N0} KB' -f ($len / 1KB) }))
}

try {
    $licDest = Join-Path $bin 'amd-fidelityfx-license.md'
    $licPart = Get-File "$base/docs/license.md" $licDest
    Move-Item -LiteralPath $licPart -Destination $licDest -Force
    Write-Host "  licence: $licDest"
} catch {
    Write-Host "  (AMD licence text could not be fetched: $($_.Exception.Message))"
}

Write-Host "  installed in $bin"

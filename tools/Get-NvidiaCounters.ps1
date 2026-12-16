#Requires -Version 5.1
# SPDX-License-Identifier: AAL
# The optional helper only installs files from NVIDIA's official archive.
[CmdletBinding()]
param([switch]$Download)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
Write-Host '盗版の雪風酱（Yukikaze20170315）  |  项目维护者 / CornerScope project maintainer'
Write-Host 'https://github.com/Yukikaze20170315/CornerScope'
Write-Host ''
$folder = Join-Path (Split-Path -Parent $PSScriptRoot) 'runtime'
$package = 'cuda_cupti-windows-x86_64-13.2.75-archive'
$uri = "https://developer.download.nvidia.com/compute/cuda/redist/cuda_cupti/windows-x86_64/$package.zip"
$zipHash = '4097fd774378c12a5cf8af1cf6c0f647b755981a3494492f300177b451113495'
$expected = [ordered]@{
    'NVIDIA-CUDA-LICENSE.txt' = '0b7b3f1644af45c0e1279e995e5daa5b465997235c16bc86c83dcdf3c3b88b05'
    'cupti64_2026.1.1.dll' = 'f712563ce77c27b9219f0cc82d18ab39a1abdd734a1669c10d69b3a94fc6630b'
    'nvperf_host.dll' = '549c362448c0438116579fdc538e9dae4104ac9f0dd4cef2ad166e2d72dabc21'
}
$missing = @()
foreach ($name in $expected.Keys) {
    $file = Join-Path $folder $name
    if (Test-Path -LiteralPath $file) {
        if ((Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash -ne $expected[$name]) {
            throw "File differs from the NVIDIA release. Use a fresh folder. No file was replaced. $name"
        }
    } else {
        $missing += $name
    }
}
if ($missing.Count -eq 0) {
    Write-Host 'All optional files are present and match NVIDIA CUPTI 13.2.75.'
    return
}
Write-Host 'Optional setup for RT, FMA, shader and DRAM activity counters.'
Write-Host 'The basic monitor works without this download.'
Write-Host 'NVIDIA CUDA license https://docs.nvidia.com/cuda/archive/13.2.1/eula/'
Write-Host 'Review the terms before downloading. You need a compatible NVIDIA driver.'
Write-Host "Download 13.9 MB from $uri"
Write-Host "Install missing files only in $folder"
if (!$Download -and (Read-Host 'Download now? [y/N]') -notin @('y','yes')) {
    Write-Host 'Cancelled. No changes made.'
    return
}
Add-Type -AssemblyName System.IO.Compression
$web = [Net.WebClient]::new()
try {
    $content = $web.DownloadData($uri)
} finally { $web.Dispose() }
$buffer = [IO.MemoryStream]::new($content, $false)
try {
    if ((Get-FileHash -InputStream $buffer -Algorithm SHA256).Hash -ne $zipHash) {
        throw 'Archive checksum mismatch. No files installed.'
    }
    $buffer.Position = 0
    $archive = [IO.Compression.ZipArchive]::new($buffer, [IO.Compression.ZipArchiveMode]::Read, $true)
    try {
        $files = @{}
        foreach ($name in $missing) {
            $path = if ($name -eq 'NVIDIA-CUDA-LICENSE.txt') { "$package/LICENSE" } else { "$package/lib/$name" }
            $entry = $archive.GetEntry($path)
            if ($null -eq $entry) { throw "Expected NVIDIA entry is missing. $name" }
            $inputFile = $entry.Open()
            try {
                if ((Get-FileHash -InputStream $inputFile -Algorithm SHA256).Hash -ne $expected[$name]) {
                    throw "Component checksum mismatch. $name"
                }
            } finally { $inputFile.Dispose() }
            $files[$name] = $entry
        }
        [void][IO.Directory]::CreateDirectory($folder)
        foreach ($name in $missing) {
            $file = Join-Path $folder $name
            $source = $files[$name].Open()
            try {
                $target = [IO.File]::Open($file, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::None)
                try { $source.CopyTo($target) } finally { $target.Dispose() }
            } finally { $source.Dispose() }
            if ((Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash -ne $expected[$name]) {
                throw "The saved file did not pass verification. $name"
            }
            Write-Host "Verified $name"
        }
    } finally { $archive.Dispose() }
} finally { $buffer.Dispose() }
Write-Host 'Done. Restart CornerScope to use the new counters. System settings were not changed.'

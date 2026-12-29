[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
$dependencyRoot = Join-Path $projectRoot 'dependencies'
$modelDirectory = Join-Path $dependencyRoot 'models'

New-Item -ItemType Directory -Path $dependencyRoot, $modelDirectory -Force | Out-Null

function Get-VerifiedFile {
    param(
        [Parameter(Mandatory)] [string] $Url,
        [Parameter(Mandatory)] [string] $Destination,
        [Parameter(Mandatory)] [string] $ExpectedSha256
    )

    if (Test-Path -LiteralPath $Destination) {
        $existingHash = (Get-FileHash -LiteralPath $Destination -Algorithm SHA256).Hash
        if ($existingHash -eq $ExpectedSha256) {
            Write-Host "Verified existing file: $(Split-Path -Leaf $Destination)"
            return
        }
    }

    $partialFile = "$Destination.partial"
    Write-Host "Downloading $(Split-Path -Leaf $Destination)..."
    Invoke-WebRequest -Uri $Url -OutFile $partialFile
    $downloadHash = (Get-FileHash -LiteralPath $partialFile -Algorithm SHA256).Hash
    if ($downloadHash -ne $ExpectedSha256) {
        throw "Checksum mismatch for $Destination. Expected $ExpectedSha256, received $downloadHash."
    }

    Move-Item -LiteralPath $partialFile -Destination $Destination -Force
    Write-Host "Verified $(Split-Path -Leaf $Destination)"
}

$runtimeArchive = Join-Path $dependencyRoot 'onnxruntime-win-x64.zip'
$runtimeFolder = Join-Path $dependencyRoot 'onnxruntime-win-x64-1.23.2'
Get-VerifiedFile `
    -Url 'https://github.com/microsoft/onnxruntime/releases/download/v1.23.2/onnxruntime-win-x64-1.23.2.zip' `
    -Destination $runtimeArchive `
    -ExpectedSha256 '0b38df9af21834e41e73d602d90db5cb06dbd1ca618948b8f1d66d607ac9f3cd'

if (!(Test-Path -LiteralPath (Join-Path $runtimeFolder 'include/onnxruntime_cxx_api.h')) -or
    !(Test-Path -LiteralPath (Join-Path $runtimeFolder 'lib/onnxruntime.dll'))) {
    Expand-Archive -LiteralPath $runtimeArchive -DestinationPath $dependencyRoot -Force
}

Get-VerifiedFile `
    -Url 'https://huggingface.co/StemSplitio/htdemucs-onnx/resolve/main/htdemucs.onnx' `
    -Destination (Join-Path $modelDirectory 'htdemucs.onnx') `
    -ExpectedSha256 '68d0bf16428ef66e692cdff8a9ccf28f1ef3f69440d57e58605a4cc55fcc5e74'

Write-Host 'Offline stem dependencies are ready. Configure the CMake project to enable them.'

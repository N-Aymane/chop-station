[CmdletBinding()]
param(
    [string] $Compiler = '',
    [switch] $BuildPlugin
)

$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
Push-Location $projectRoot
try {
    if ($BuildPlugin) {
        cmake -S . -B build -G 'Visual Studio 17 2022' -A x64
        if ($LASTEXITCODE -ne 0) { throw 'CMake configuration failed.' }
        cmake --build build --config Release --target ChopStation_VST3 ChopStation_Standalone --parallel 1
        if ($LASTEXITCODE -ne 0) { throw 'Plugin build failed.' }
    }

    if (!$Compiler) {
        $localCompiler = Join-Path $projectRoot 'dependencies/inno-setup/ISCC.exe'
        if (Test-Path -LiteralPath $localCompiler) {
            $Compiler = $localCompiler
        } else {
            $found = Get-Command ISCC.exe -ErrorAction SilentlyContinue
            if ($found) { $Compiler = $found.Source }
            else {
                $installedCompiler = Join-Path ${env:ProgramFiles(x86)} 'Inno Setup 6/ISCC.exe'
                if (Test-Path -LiteralPath $installedCompiler) { $Compiler = $installedCompiler }
            }
        }
    }
    if (!$Compiler -or !(Test-Path -LiteralPath $Compiler)) {
        throw 'Install Inno Setup 6, or supply the path to its ISCC.exe using -Compiler.'
    }

    $standalone = Join-Path $projectRoot 'build/ChopStation_artefacts/Release/Standalone'
    $vst = Join-Path $projectRoot 'build/ChopStation_artefacts/Release/VST3/Chop Station.vst3/Contents/x86_64-win'
    $required = @(
        (Join-Path $standalone 'Chop Station.exe'), (Join-Path $standalone 'htdemucs.onnx'),
        (Join-Path $standalone 'onnxruntime.dll'), (Join-Path $vst 'Chop Station.vst3'),
        (Join-Path $vst 'htdemucs.onnx'), (Join-Path $vst 'onnxruntime.dll'),
        (Join-Path $projectRoot 'dependencies/vc_redist.x64.exe')
    )
    foreach ($file in $required) {
        if (!(Test-Path -LiteralPath $file -PathType Leaf)) { throw "Required installer input is missing: $file" }
    }

    foreach ($name in @('htdemucs.onnx', 'onnxruntime.dll', 'DEMUCS-LICENSE.txt', 'MODEL-NOTICE.md', 'ONNXRuntime-LICENSE.txt', 'ONNXRuntime-ThirdPartyNotices.txt', 'Inter-LICENSE.txt', 'JetBrainsMono-OFL.txt', 'MINIMP3-LICENSE.txt')) {
        $standaloneHash = (Get-FileHash -LiteralPath (Join-Path $standalone $name) -Algorithm SHA256).Hash
        $vstHash = (Get-FileHash -LiteralPath (Join-Path $vst $name) -Algorithm SHA256).Hash
        if ($standaloneHash -ne $vstHash) { throw "Standalone and VST3 assets do not match: $name" }
    }

    $runtime = $required[-1]
    $signature = Get-AuthenticodeSignature -FilePath $runtime
    if ($signature.Status -ne 'Valid' -or $signature.SignerCertificate.Subject -notmatch 'Microsoft Corporation') {
        throw 'The bundled VC++ redistributable does not have a valid Microsoft signature.'
    }

    & $Compiler (Join-Path $projectRoot 'installer/ChopStation.iss')
    if ($LASTEXITCODE -ne 0) { throw 'Installer compilation failed.' }
    Get-Item (Join-Path $projectRoot 'build/installer/ChopStation-Windows-x64-Setup.exe')
} finally {
    Pop-Location
}

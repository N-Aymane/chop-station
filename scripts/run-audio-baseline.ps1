param([switch]$AI)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
Set-Location $root
$out = Join-Path $root ('reports/testing/run-' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
New-Item -ItemType Directory -Force $out | Out-Null
$results = @()
$ctest = Join-Path $root 'dependencies/cmake/cmake/data/bin/ctest.exe'
if (!(Test-Path $ctest)) { $ctest = (Get-Command ctest).Source }
& $ctest --test-dir build -C Release --output-on-failure --output-junit (Join-Path $out 'ctest.xml') *> (Join-Path $out 'ctest.log')
$results += @{ test='ctest'; exit_code=$LASTEXITCODE }
$plugin = Join-Path $root 'build/ChopStation_artefacts/Release/VST3/Chop Station.vst3'
$validator = Join-Path $root 'dependencies/pluginval/pluginval.exe'
if ((Test-Path $validator) -and (Test-Path $plugin)) {
    $process = Start-Process -FilePath $validator -ArgumentList @('--validate', ('"' + $plugin + '"'), '--strictness-level', '5', '--output-dir', ('"' + $out + '"'), '--output-filename', 'pluginval.txt') -WindowStyle Hidden -Wait -PassThru
    $passed = ($process.ExitCode -eq 0) -and (Test-Path (Join-Path $out 'pluginval.txt')) -and [bool](Select-String -Path (Join-Path $out 'pluginval.txt') -Pattern '^SUCCESS$')
    $results += @{ test='pluginval'; exit_code=$process.ExitCode; success=$passed }
} else { $results += @{ test='pluginval'; status='skipped'; reason='Missing local validator or plugin build' } }
if ($AI) {
    $model = Join-Path $plugin 'Contents/x86_64-win/htdemucs.onnx'
    if (Test-Path $model) {
        & (Join-Path $root 'build/Release/ChopStationSmoke.exe') --ai $model *> (Join-Path $out 'ai.log')
        $results += @{ test='ai'; exit_code=$LASTEXITCODE }
    } else { $results += @{ test='ai'; status='skipped'; reason='No packaged model' } }
} else { $results += @{ test='ai'; status='skipped'; reason='Pass -AI to enable slow test' } }
$results | ConvertTo-Json -Depth 4 | Set-Content (Join-Path $out 'results.json')
$results | Format-Table
if ($results | Where-Object { ($_.ContainsKey('exit_code') -and $_.exit_code -ne 0) -or ($_.ContainsKey('success') -and !$_.success) }) { exit 1 }

[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$ApplicationRoot,

    [Parameter(Mandatory = $true)]
    [string]$OutputDirectory
)

$ErrorActionPreference = 'Stop'

$applicationRootPath = [IO.Path]::GetFullPath($ApplicationRoot)
$applicationPath = Join-Path $applicationRootPath 'bin\planetcapture.exe'
$cliPath = Join-Path $applicationRootPath 'tools\planetcapture_cli.exe'
$repairPath = Join-Path $applicationRootPath 'tools\planetcapture_ser_repair.exe'

foreach ($requiredPath in @($applicationPath, $cliPath, $repairPath)) {
    if (-not (Test-Path -LiteralPath $requiredPath -PathType Leaf)) {
        throw "Required handoff executable is missing: $requiredPath"
    }
}

$outputPath = [IO.Path]::GetFullPath($OutputDirectory)
if (Test-Path -LiteralPath $outputPath) {
    $existing = @(Get-ChildItem -LiteralPath $outputPath -Force)
    if ($existing.Count -gt 0) {
        throw "Output directory must be new or empty: $outputPath"
    }
} else {
    New-Item -ItemType Directory -Path $outputPath | Out-Null
}

function Invoke-PlanetCaptureSmoke {
    param(
        [Parameter(Mandatory = $true)]
        [string]$Name,

        [Parameter(Mandatory = $true)]
        [string]$Switch,

        [string]$ArtifactPath
    )

    $arguments = @($Switch)
    if ($ArtifactPath) {
        $arguments += ('"' + $ArtifactPath.Replace('"', '\"') + '"')
    }

    $startedUtc = [DateTime]::UtcNow
    $process = Start-Process `
        -FilePath $applicationPath `
        -ArgumentList $arguments `
        -WorkingDirectory $applicationRootPath `
        -WindowStyle Hidden `
        -Wait `
        -PassThru
    $elapsed = [DateTime]::UtcNow - $startedUtc

    if ($process.ExitCode -ne 0) {
        throw "$Name failed with exit code $($process.ExitCode)"
    }

    [ordered]@{
        name = $Name
        status = 'passed'
        exitCode = $process.ExitCode
        elapsedMilliseconds = [math]::Round($elapsed.TotalMilliseconds)
        artifact = $ArtifactPath
    }
}

$smokeEnvironment = @{
    PLANETCAPTURE_SOFTWARE_ONLY = '1'
    PLANETCAPTURE_HEADLESS = '1'
    QT_QPA_PLATFORM = 'offscreen'
    PLANETCAPTURE_TEST_SETTINGS_DIRECTORY = (Join-Path $outputPath 'isolated-settings')
}
$previousEnvironment = @{}
foreach ($name in $smokeEnvironment.Keys) {
    $previousEnvironment[$name] = [Environment]::GetEnvironmentVariable($name, 'Process')
    [Environment]::SetEnvironmentVariable(
        $name, [string]$smokeEnvironment[$name], 'Process')
}

try {
$results = @()
$results += Invoke-PlanetCaptureSmoke `
    -Name 'application-lifecycle' `
    -Switch '--lifecycle-smoke'
$results += Invoke-PlanetCaptureSmoke `
    -Name 'diagnostics' `
    -Switch '--diagnostics-smoke' `
    -ArtifactPath (Join-Path $outputPath 'diagnostics-smoke.json')
$results += Invoke-PlanetCaptureSmoke `
    -Name 'workspace' `
    -Switch '--workspace-smoke' `
    -ArtifactPath (Join-Path $outputPath 'workspace-smoke.json')
$results += Invoke-PlanetCaptureSmoke `
    -Name 'capture-formats' `
    -Switch '--formats-smoke' `
    -ArtifactPath (Join-Path $outputPath 'formats-smoke')
$results += Invoke-PlanetCaptureSmoke `
    -Name 'synchronized-multicamera-recording' `
    -Switch '--multicamera-smoke' `
    -ArtifactPath (Join-Path $outputPath 'multicamera-smoke.json')
$results += Invoke-PlanetCaptureSmoke `
    -Name 'record-duration' `
    -Switch '--record-smoke' `
    -ArtifactPath (Join-Path $outputPath 'record-duration.ser')
$results += Invoke-PlanetCaptureSmoke `
    -Name 'frame-limit-30' `
    -Switch '--frame-limit-smoke' `
    -ArtifactPath (Join-Path $outputPath 'frame-limit-30.ser')
$results += Invoke-PlanetCaptureSmoke `
    -Name 'time-limit' `
    -Switch '--time-limit-smoke' `
    -ArtifactPath (Join-Path $outputPath 'time-limit.ser')
$results += Invoke-PlanetCaptureSmoke `
    -Name 'pre-record-buffer' `
    -Switch '--prerecord-smoke' `
    -ArtifactPath (Join-Path $outputPath 'prerecord-60.ser')
$results += Invoke-PlanetCaptureSmoke `
    -Name 'quality-gate' `
    -Switch '--quality-gate-smoke' `
    -ArtifactPath (Join-Path $outputPath 'quality-gate.ser')
$results += Invoke-PlanetCaptureSmoke `
    -Name 'advanced-script' `
    -Switch '--script-smoke' `
    -ArtifactPath (Join-Path $outputPath 'script-smoke')
$results += Invoke-PlanetCaptureSmoke `
    -Name 'automatic-capture' `
    -Switch '--autorun-smoke' `
    -ArtifactPath (Join-Path $outputPath 'autorun-smoke')
$results += Invoke-PlanetCaptureSmoke `
    -Name 'guiding-controller' `
    -Switch '--guiding-smoke'
$results += Invoke-PlanetCaptureSmoke `
    -Name 'auto-exposure' `
    -Switch '--autoexposure-smoke'
$results += Invoke-PlanetCaptureSmoke `
    -Name 'seeing-trigger' `
    -Switch '--seeing-smoke' `
    -ArtifactPath (Join-Path $outputPath 'seeing-smoke')
$results += Invoke-PlanetCaptureSmoke `
    -Name 'field-tools' `
    -Switch '--field-tools-smoke' `
    -ArtifactPath (Join-Path $outputPath 'field-tools-smoke')
$results += Invoke-PlanetCaptureSmoke `
    -Name 'scientific-tools' `
    -Switch '--scientific-tools-smoke' `
    -ArtifactPath (Join-Path $outputPath 'scientific-tools-smoke')
$results += Invoke-PlanetCaptureSmoke `
    -Name 'advanced-field-suite' `
    -Switch '--advanced-field-smoke' `
    -ArtifactPath (Join-Path $outputPath 'advanced-field-smoke')
$results += Invoke-PlanetCaptureSmoke `
    -Name 'solar-observing' `
    -Switch '--solar-smoke' `
    -ArtifactPath (Join-Path $outputPath 'solar-smoke')

# This scenario intentionally runs twice against the same isolated settings.
# The first process prepares a named suite and removes one globally persisted
# row; the second must recreate that exact missing peripheral instance from the
# suite itself.
$connectionMemoryReport = Join-Path $outputPath 'connection-memory-smoke.json'
$results += Invoke-PlanetCaptureSmoke `
    -Name 'connection-memory-prepare' `
    -Switch '--connection-memory-smoke' `
    -ArtifactPath $connectionMemoryReport
$results += Invoke-PlanetCaptureSmoke `
    -Name 'connection-memory-restore' `
    -Switch '--connection-memory-smoke' `
    -ArtifactPath $connectionMemoryReport

$connectionMemory = Get-Content -LiteralPath $connectionMemoryReport `
    -Raw -Encoding UTF8 | ConvertFrom-Json
if ($connectionMemory.result -ne 'passed' -or
    -not $connectionMemory.profileRequiresSecondPeripheral -or
    -not $connectionMemory.missingProfileInstanceRestored) {
    throw 'Connection-memory topology round-trip did not restore the missing device instance'
}

$cliOutput = Join-Path $outputPath 'cli-32.ser'
& $cliPath $cliOutput
if ($LASTEXITCODE -ne 0) {
    throw "Command-line capture failed with exit code $LASTEXITCODE"
}
$results += [ordered]@{
    name = 'command-line-capture'
    status = 'passed'
    exitCode = 0
    artifact = $cliOutput
}

$serResults = @()
foreach ($serFile in Get-ChildItem -LiteralPath $outputPath -Recurse -Filter '*.ser' -File) {
    $validation = 'repair-tool'
    $sidecarPath = $serFile.FullName + '.json'
    $sidecar = $null
    $completedZeroFrame = $false
    if (Test-Path -LiteralPath $sidecarPath -PathType Leaf) {
        $sidecar = Get-Content -LiteralPath $sidecarPath -Raw -Encoding UTF8 | ConvertFrom-Json
        if ($sidecar.status -ne 'completed') {
            throw "Session manifest is not completed for $($serFile.FullName): $($sidecar.status)"
        }
        $completedZeroFrame = $serFile.Length -eq 178 -and
            [uint64]$sidecar.recordedFrames -eq 0
    }
    if ($completedZeroFrame) {
        $validation = 'completed-zero-frame-manifest'
    } else {
        & $repairPath $serFile.FullName
        if ($LASTEXITCODE -ne 0) {
            throw "SER validation failed for $($serFile.FullName)"
        }
    }
    $serResults += [ordered]@{
        path = $serFile.FullName.Substring($outputPath.Length).TrimStart('\')
        bytes = $serFile.Length
        sha256 = (Get-FileHash -LiteralPath $serFile.FullName -Algorithm SHA256).Hash
        status = 'finalized'
        validation = $validation
    }
}

$externalValidation = [ordered]@{
    ffprobe = 'not-installed'
    avi = 'not-checked'
}
$ffprobe = Get-Command ffprobe -ErrorAction SilentlyContinue
$aviPath = Join-Path $outputPath 'formats-smoke\capture-avi.avi'
if ($ffprobe -and (Test-Path -LiteralPath $aviPath -PathType Leaf)) {
    $probeJson = & $ffprobe.Source `
        -v error `
        -select_streams 'v:0' `
        -show_entries 'stream=codec_name,width,height,nb_frames' `
        -of json `
        $aviPath
    if ($LASTEXITCODE -ne 0) {
        throw "External AVI validation failed with exit code $LASTEXITCODE"
    }
    $probe = $probeJson | ConvertFrom-Json
    if (-not $probe.streams -or [int]$probe.streams[0].nb_frames -ne 12) {
        throw 'External AVI validation did not find the expected 12 frames'
    }
    $externalValidation.ffprobe = $ffprobe.Source
    $externalValidation.avi = 'passed'
}

$summary = [ordered]@{
    schemaVersion = 1
    application = 'PlanetCapture'
    applicationVersion = '0.3.9'
    createdUtc = [DateTime]::UtcNow.ToString('o')
    host = [Environment]::MachineName
    applicationSha256 = (Get-FileHash -LiteralPath $applicationPath -Algorithm SHA256).Hash
    result = 'passed'
    tests = $results
    serFiles = $serResults
    externalValidation = $externalValidation
}

$summaryPath = Join-Path $outputPath 'software-smoke-summary.json'
$summary | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $summaryPath -Encoding UTF8

Write-Host "PlanetCapture device-machine software smoke passed."
Write-Host "Summary: $summaryPath"
} finally {
    foreach ($name in $smokeEnvironment.Keys) {
        [Environment]::SetEnvironmentVariable(
            $name, $previousEnvironment[$name], 'Process')
    }
}

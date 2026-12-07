param(
    [Parameter(Mandatory)][string] $ImageFolder,
    [string] $ViewerPath = (Join-Path $PSScriptRoot '..\build\Windows\Clang22-x64\Release\bin\OIViewer.exe'),
    [string] $OutputDirectory,
    [ValidateSet('Wheel', 'ScrollbarDrag')][string] $InputMode = 'Wheel',
    [ValidateSet('CPU', 'GeneralProfile', 'GPU')][string] $WprProfile = 'CPU'
)

$ErrorActionPreference = 'Stop'
$ImageFolder = (Resolve-Path -LiteralPath $ImageFolder).Path
$ViewerPath = (Resolve-Path -LiteralPath $ViewerPath).Path
if (-not (Test-Path -LiteralPath $ImageFolder -PathType Container)) {
    throw "ImageFolder must be a folder: $ImageFolder"
}
$imageCount = (Get-ChildItem -LiteralPath $ImageFolder -File).Count
if ($imageCount -lt 2) {
    throw "The profile needs at least two images: $ImageFolder"
}
if (-not $OutputDirectory) {
    $OutputDirectory = Join-Path (Split-Path -Parent (Split-Path -Parent $ViewerPath)) `
        ("profile-thumbnail-code-driven-{0}" -f (Get-Date -Format 'yyyyMMdd-HHmmss'))
}
[void](New-Item -ItemType Directory -Force -Path $OutputDirectory)
$OutputDirectory = (Resolve-Path -LiteralPath $OutputDirectory).Path
$wprPath = Join-Path $env:windir 'System32\wpr.exe'
$sessionName = 'CodexWRP_' + [guid]::NewGuid().ToString('N')
$runId = [guid]::NewGuid().ToString('N')
$tracePath = Join-Path $OutputDirectory 'sampling.etl'
$stdoutPath = Join-Path $OutputDirectory 'viewer-stdout.txt'
$stderrPath = Join-Path $OutputDirectory 'viewer-stderr.txt'
$markerPath = Join-Path $OutputDirectory 'profile-markers.txt'
$process = $null
$started = $false
$stopped = $false
$profileStartedUtc = [DateTime]::UtcNow

function Invoke-Wpr([string[]] $Arguments) {
    & $wprPath @Arguments
    if ($LASTEXITCODE -ne 0) {
        throw "WPR failed ($LASTEXITCODE): $($Arguments -join ' ')"
    }
}

function Wait-ForProfileMarker([string] $Marker, [int] $TimeoutSeconds) {
    $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
    while ([DateTime]::UtcNow -lt $deadline) {
        if (Test-Path -LiteralPath $markerPath) {
            $output = Get-Content -LiteralPath $markerPath -Raw
            if ($output.Contains($Marker)) { return }
            if ($output.Contains('ERROR')) { throw "The in-app driver failed: $output" }
        }
        if ($process.HasExited) {
            $details = if (Test-Path -LiteralPath $stderrPath) { Get-Content -LiteralPath $stderrPath -Raw } else { '' }
            throw "OIViewer exited before '$Marker' (code $($process.ExitCode)). $details"
        }
        Start-Sleep -Milliseconds 100
    }
    throw "Timed out waiting for the in-app marker '$Marker'."
}

try {
    Invoke-Wpr @('-start', $WprProfile, '-filemode', '-recordtempto', $OutputDirectory, '-instancename', $sessionName)
    $started = $true
    $beginLabel = "CodexWRP.Begin.$runId"
    $endLabel = "CodexWRP.End.$runId"
    $arguments = @('--profile-thumbnail-scroll', '--profile-thumbnail-scroll-marker', ('"{0}"' -f $markerPath))
    if ($InputMode -eq 'ScrollbarDrag') { $arguments += '--profile-thumbnail-scrollbar-drag' }
    $arguments += ('"{0}"' -f $ImageFolder)
    $process = Start-Process -FilePath $ViewerPath -ArgumentList $arguments `
        -WorkingDirectory (Split-Path -Parent $ViewerPath) `
        -WindowStyle Normal -PassThru -RedirectStandardOutput $stdoutPath -RedirectStandardError $stderrPath

    Wait-ForProfileMarker 'BEGIN' 240
    $profileStartedUtc = [DateTime]::UtcNow
    Invoke-Wpr @('-marker', $beginLabel, '-instancename', $sessionName)
    Wait-ForProfileMarker 'END' 45
    Invoke-Wpr @('-marker', $endLabel, '-instancename', $sessionName)
    Invoke-Wpr @('-stop', $tracePath, '-instancename', $sessionName)
    $stopped = $true

    [ordered]@{
        schema_version = 1
        profile_started_utc = $profileStartedUtc.ToString('o')
        completed_utc = [DateTime]::UtcNow.ToString('o')
        image_folder = $ImageFolder
        image_count = $imageCount
        process_id = $process.Id
        input_mode = $InputMode
        wpr_profile = $WprProfile
        workload = "in-app vertical $InputMode; wait until all folder thumbnail residency requests are resident or failed, prewarm drawing resources with two unmeasured scroll sweeps, settle for 2 seconds, then capture 20 seconds of synthetic UI-thread input at a 16 ms timer interval"
        begin_marker = $beginLabel
        end_marker = $endLabel
        trace_path = $tracePath
        stdout_path = $stdoutPath
        stderr_path = $stderrPath
        marker_path = $markerPath
    } | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $OutputDirectory 'profile-manifest.json') -Encoding utf8
    Write-Host "Trace: $tracePath"
    Write-Host "Profile markers: $markerPath"
} finally {
    if ($started -and -not $stopped) {
        & $wprPath -stop (Join-Path $OutputDirectory 'sampling-failed.etl') -instancename $sessionName
    }
    if ($process -and -not $process.HasExited) {
        Stop-Process -Id $process.Id -Force
    }
}

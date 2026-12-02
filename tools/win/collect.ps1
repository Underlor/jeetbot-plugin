<#
.SYNOPSIS
  Gathers what a test run leaves behind: copies the newest OBS log and analyses the newest recording.
.DESCRIPTION
  The log is checked for the test-build marker lines:
    default   : fails when the log has "bench hooks compiled in" (the wrong build was loaded).
    -Measured : fails when the log lacks "bench hooks compiled in" or "conflict detection IGNORED".
  The recording (newest *.mkv in -RecordingDir) is passed to tools\analyze_tracks.py (Python, numpy, ffmpeg).
.EXAMPLE
  .\collect.ps1 -Measured -ObsFolder C:\obs\33.0.3-bench -Out C:\results\run1
.PARAMETER Measured
  The run used the test build started through obs-bench.bat.
.PARAMETER ObsFolder
  A portable OBS folder; its logs are in <folder>\config\obs-studio\logs. Without it: %APPDATA%\obs-studio\logs.
.PARAMETER LogDir
  Log folder, overrides the two above.
.PARAMETER RecordingDir
  Where recordings are written (default: the Videos folder).
.PARAMETER Out
  Output folder (default: .\collected-<timestamp>).
.PARAMETER Python
  Python command (default: python).
.PARAMETER Stalls
  Comma-separated stall times in seconds, passed on to analyze_tracks.py --stalls.
#>
param(
  [switch]$Measured,
  [string]$ObsFolder = '',
  [string]$LogDir = '',
  [string]$RecordingDir = '',
  [string]$Out = '',
  [string]$Python = 'python',
  [string[]]$Stalls = @()
)
$ErrorActionPreference = 'Stop'

if (-not $LogDir) {
  if ($ObsFolder) { $LogDir = Join-Path $ObsFolder 'config\obs-studio\logs' }
  else { $LogDir = Join-Path $env:APPDATA 'obs-studio\logs' }
}
if (-not $RecordingDir) { $RecordingDir = [Environment]::GetFolderPath('MyVideos') }
if (-not $Out) { $Out = Join-Path (Get-Location) ('collected-' + (Get-Date -Format 'yyyyMMdd-HHmmss')) }
New-Item -ItemType Directory -Force $Out | Out-Null

function Test-LogMarkers([string]$Path, [bool]$IsMeasured) {
  $text = Get-Content -Raw -LiteralPath $Path
  $hooks = $text.Contains('bench hooks compiled in')
  $ignored = $text.Contains('conflict detection IGNORED')
  $problems = @()
  if ($IsMeasured) {
    if (-not $hooks) { $problems += 'log lacks "bench hooks compiled in": this is not the test build' }
    if (-not $ignored) { $problems += 'log lacks "conflict detection IGNORED": start OBS through obs-bench.bat' }
  } elseif ($hooks) {
    $problems += 'log has "bench hooks compiled in": the test build was loaded, this run is not valid'
  }
  return $problems
}

$failed = $false
$log = Get-ChildItem -LiteralPath $LogDir -Filter '*.txt' -File -ErrorAction SilentlyContinue |
  Sort-Object LastWriteTime -Descending | Select-Object -First 1
if (-not $log) {
  Write-Host "FAIL: no log in $LogDir"
  $failed = $true
} else {
  Copy-Item -LiteralPath $log.FullName -Destination $Out
  Write-Host "log: $($log.FullName)"
  foreach ($p in (Test-LogMarkers $log.FullName $Measured.IsPresent)) {
    Write-Host "FAIL: $p"
    $failed = $true
  }
}

$rec = Get-ChildItem -LiteralPath $RecordingDir -Filter '*.mkv' -File -ErrorAction SilentlyContinue |
  Sort-Object LastWriteTime -Descending | Select-Object -First 1
if (-not $rec) {
  Write-Host "note: no .mkv recording in $RecordingDir"
} else {
  Write-Host "recording: $($rec.FullName)"
  $script = Join-Path $PSScriptRoot '..\analyze_tracks.py'
  $base = Join-Path $Out $rec.BaseName
  $pyArgs = @($script, $rec.FullName, '--csv', "$base.csv", '--json', "$base.json")
  if ($Stalls) { $pyArgs += @('--stalls', ($Stalls -join ',')) }
  $prevErrorActionPreference = $ErrorActionPreference
  $ErrorActionPreference = 'Continue'
  & $Python @pyArgs 2>&1 | ForEach-Object { "$_" } | Tee-Object -FilePath "$base.txt"
  $ErrorActionPreference = $prevErrorActionPreference
  if ($LASTEXITCODE) { Write-Host 'FAIL: analyze_tracks.py failed'; $failed = $true }
}

Write-Host "collected in $Out"
if ($failed) { exit 1 }
exit 0

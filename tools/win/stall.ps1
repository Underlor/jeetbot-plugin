<#
.SYNOPSIS
  Freezes obs64.exe for half a second, several times (pssuspend from Sysinternals).
.EXAMPLE
  .\stall.ps1 -Count 5 -Every 30
.PARAMETER Count
  Number of freezes (default 5).
.PARAMETER Every
  Seconds between the start of one freeze and the start of the next (default 30).
.PARAMETER PsSuspend
  Path of pssuspend64.exe or pssuspend.exe; default: the first one found on PATH.
#>
param(
  [int]$Count = 5,
  [int]$Every = 30,
  [string]$PsSuspend = ''
)
$ErrorActionPreference = 'Stop'

if (-not $PsSuspend) {
  foreach ($n in 'pssuspend64.exe', 'pssuspend.exe') {
    $c = Get-Command $n -ErrorAction SilentlyContinue
    if ($c) { $PsSuspend = $c.Source; break }
  }
}
if (-not $PsSuspend) { throw 'pssuspend not found: install Sysinternals PsTools or pass -PsSuspend <path>' }

for ($i = 1; $i -le $Count; $i++) {
  $t0 = Get-Date
  Write-Host ("{0:HH:mm:ss.fff} stall {1}/{2}" -f $t0, $i, $Count)
  try {
    & $PsSuspend -accepteula obs64.exe | Out-Null
    Start-Sleep -Milliseconds 500
  } finally {
    & $PsSuspend -accepteula -r obs64.exe | Out-Null
  }
  if ($i -lt $Count) {
    $wait = $Every - ((Get-Date) - $t0).TotalSeconds
    if ($wait -gt 0) { Start-Sleep -Milliseconds ([int]($wait * 1000)) }
  }
}

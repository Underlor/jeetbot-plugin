# Fails unless the release folder holds exactly these three archives and each holds exactly the files listed here: two
# modules, each DLL in four places (.github/scripts/Package-Windows.ps1 says why), symbols only in the -pdb zip.
#   tools/check_package.ps1 [-ReleaseDir <folder with the archives>]
[CmdletBinding()]
param([string] $ReleaseDir = "$PSScriptRoot/../release")

$ErrorActionPreference = 'Stop'

$BuildSpec = Get-Content -Raw -Path "$PSScriptRoot/../buildspec.json" | ConvertFrom-Json
$Prefix = "$($BuildSpec.name)-$($BuildSpec.version)-windows-x64"

$Archives = [ordered] @{
    "$Prefix.zip"          = @(
        'LICENSE.txt'
        'README-install.txt'
        'jeetbot/jeetbot.dll'
        'jeetbot/bin/64bit/jeetbot.dll'
        'jeetbot/data/locale/en-US.ini'
        'jeetbot/data/locale/ru-RU.ini'
        'jeetbot-link/jeetbot-link.dll'
        'jeetbot-link/bin/64bit/jeetbot-link.dll'
        'jeetbot-link/data/locale/en-US.ini'
        'jeetbot-link/data/locale/ru-RU.ini'
    )
    "$Prefix-portable.zip" = @(
        'LICENSE.txt'
        'README-install.txt'
        'plugins/jeetbot/jeetbot.dll'
        'plugins/jeetbot/data/locale/en-US.ini'
        'plugins/jeetbot/data/locale/ru-RU.ini'
        'plugins/jeetbot-link/jeetbot-link.dll'
        'plugins/jeetbot-link/data/locale/en-US.ini'
        'plugins/jeetbot-link/data/locale/ru-RU.ini'
        'obs-plugins/64bit/jeetbot.dll'
        'obs-plugins/64bit/jeetbot-link.dll'
        'data/obs-plugins/jeetbot/locale/en-US.ini'
        'data/obs-plugins/jeetbot/locale/ru-RU.ini'
        'data/obs-plugins/jeetbot-link/locale/en-US.ini'
        'data/obs-plugins/jeetbot-link/locale/ru-RU.ini'
    )
    "$Prefix-pdb.zip"      = @(
        'jeetbot.pdb'
        'jeetbot-link.pdb'
    )
}

Add-Type -AssemblyName System.IO.Compression.FileSystem

$ReleaseDir = (Resolve-Path -Path $ReleaseDir).Path
$Problems = @()
foreach ( $Zip in Get-ChildItem -Path $ReleaseDir -Filter '*.zip' -File ) {
    if ( $Zip.Name -cnotin $Archives.Keys ) {
        $Problems += "extra archive: $($Zip.Name)"
    }
}
foreach ( $Name in $Archives.Keys ) {
    $Path = Join-Path -Path $ReleaseDir -ChildPath $Name
    if ( -not ( Test-Path -PathType Leaf -Path $Path ) ) {
        $Problems += "missing archive: $Name"
        continue
    }
    $Zip = [IO.Compression.ZipFile]::OpenRead($Path)
    try {
        # an entry of a folder ends with a slash
        $Files = @($Zip.Entries | ForEach-Object { $_.FullName.Replace('\', '/') } | Where-Object { $_ -notlike '*/' })
    } finally {
        $Zip.Dispose()
    }
    $Problems += @($Archives[$Name] | Where-Object { $_ -cnotin $Files } | ForEach-Object { "${Name}: missing $_" })
    $Problems += @($Files | Where-Object { $_ -cnotin $Archives[$Name] } | ForEach-Object { "${Name}: extra $_" })
}

if ( $Problems ) {
    $Problems | ForEach-Object { Write-Host $_ }
    throw "the archives in $ReleaseDir do not hold what they should"
}

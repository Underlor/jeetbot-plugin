[CmdletBinding()]
param(
    [ValidateSet('x64')]
    [string] $Target = 'x64',
    [ValidateSet('Debug', 'RelWithDebInfo', 'Release', 'MinSizeRel')]
    [string] $Configuration = 'RelWithDebInfo'
)

$ErrorActionPreference = 'Stop'

if ( $DebugPreference -eq 'Continue' ) {
    $VerbosePreference = 'Continue'
    $InformationPreference = 'Continue'
}

if ( $env:CI -eq $null ) {
    throw "Package-Windows.ps1 requires CI environment"
}

if ( ! ( [System.Environment]::Is64BitOperatingSystem ) ) {
    throw "Packaging script requires a 64-bit system to build and run."
}

if ( $PSVersionTable.PSVersion -lt '7.2.0' ) {
    Write-Warning 'The packaging script requires PowerShell Core 7. Install or upgrade your PowerShell version: https://aka.ms/pscore6'
    exit 2
}

# Three files for users from one build of the two modules, <name> and <name>-link, all with the same DLLs and no debug
# symbols:
#   <name>-<version>-windows-x64.zip            installed OBS: the folders <module> go to %ProgramData%\obs-studio\plugins
#   <name>-<version>-windows-x64-portable.zip   portable OBS: unpacked into the OBS folder
#   <name>-<version>-windows-x64-setup.exe      installed OBS: writes the same folders as the first zip, one component each
# and <name>-<version>-windows-x64-pdb.zip with <module>.pdb, the symbols of those DLLs, for reading crash reports.
# Where each OBS version looks:
#   OBS 33, installed: plugins\<module>\<module>.dll. It also reads plugins\<module>\bin\64bit, but lists a plugin found
#     there as "Legacy" and skips that copy when the first one is loaded.
#   OBS 31.1 and 32, installed: plugins\<module>\bin\64bit\<module>.dll only.
#   OBS 33, portable: <OBS>\plugins\<module>\<module>.dll; <OBS>\obs-plugins\64bit as "Legacy", skipped the same way.
#   OBS 31.1 and 32, portable: <OBS>\obs-plugins\64bit\<module>.dll with <OBS>\data\obs-plugins\<module> only.
# So each package carries both places, and every version loads exactly one copy of each module.
# tools/check_package.ps1 holds the exact content of the archives.
function Package {
    trap {
        Write-Error $_
        exit 2
    }

    $ProjectRoot = Resolve-Path -Path "$PSScriptRoot/../.."
    $BuildSpecFile = "${ProjectRoot}/buildspec.json"

    $UtilityFunctions = Get-ChildItem -Path $PSScriptRoot/utils.pwsh/*.ps1 -Recurse

    foreach( $Utility in $UtilityFunctions ) {
        Write-Debug "Loading $($Utility.FullName)"
        . $Utility.FullName
    }

    $BuildSpec = Get-Content -Path ${BuildSpecFile} -Raw | ConvertFrom-Json
    $ProductName = $BuildSpec.name
    $ProductVersion = $BuildSpec.version

    $OutputName = "${ProductName}-${ProductVersion}-windows-${Target}"
    $Release = [IO.Path]::GetFullPath("${ProjectRoot}/release")
    $Built = "${Release}/${Configuration}"
    $Stage = [IO.Path]::GetFullPath("${Release}/stage")
    $Modules = $ProductName, "${ProductName}-link"

    $Dlls = $Modules | ForEach-Object { "${Built}/$_/bin/64bit/$_.dll" }
    $Pdbs = $Modules | ForEach-Object { "${Built}/$_/bin/64bit/$_.pdb" }
    foreach ( $File in $Dlls + $Pdbs ) {
        if ( -not ( Test-Path -PathType Leaf -Path $File ) ) {
            throw "${File} is missing"
        }
    }

    Remove-Item -Recurse -Force -ErrorAction SilentlyContinue -Path @(
        $Stage
        "${Release}/${ProductName}-*-windows-*"
    )

    $InstalledRoot = "${Stage}/installed"
    $PortableRoot = "${Stage}/portable"
    New-Item -ItemType Directory -Force -Path @(
        "${PortableRoot}/obs-plugins/64bit"
        "${PortableRoot}/data/obs-plugins"
    ) | Out-Null

    foreach ( $Module in $Modules ) {
        $Dll = "${Built}/${Module}/bin/64bit/${Module}.dll"
        $Data = "${Built}/${Module}/data"

        Log-Group "Staging ${Module} for installed OBS..."
        $Plugin = "${InstalledRoot}/${Module}"
        New-Item -ItemType Directory -Force -Path "${Plugin}/bin/64bit" | Out-Null
        Copy-Item -Path $Dll -Destination $Plugin
        Copy-Item -Path $Dll -Destination "${Plugin}/bin/64bit"
        Copy-Item -Recurse -Path $Data -Destination $Plugin

        Log-Group "Staging ${Module} for portable OBS..."
        New-Item -ItemType Directory -Force -Path "${PortableRoot}/plugins/${Module}" | Out-Null
        Copy-Item -Path $Dll -Destination "${PortableRoot}/plugins/${Module}"
        Copy-Item -Recurse -Path $Data -Destination "${PortableRoot}/plugins/${Module}"
        Copy-Item -Path $Dll -Destination "${PortableRoot}/obs-plugins/64bit"
        Copy-Item -Recurse -Path $Data -Destination "${PortableRoot}/data/obs-plugins/${Module}"
    }

    foreach ( $Root in $InstalledRoot, $PortableRoot ) {
        Copy-Item -Path "${ProjectRoot}/packaging/windows/README-install.txt" -Destination $Root
        Copy-Item -Path "${ProjectRoot}/LICENSE" -Destination "${Root}/LICENSE.txt"
    }

    Log-Group "Archiving ${ProductName}..."
    Compress-Archive -Force -CompressionLevel Optimal -Path "${InstalledRoot}/*" -DestinationPath "${Release}/${OutputName}.zip"
    Compress-Archive -Force -CompressionLevel Optimal -Path "${PortableRoot}/*" -DestinationPath "${Release}/${OutputName}-portable.zip"
    Compress-Archive -Force -CompressionLevel Optimal -Path $Pdbs -DestinationPath "${Release}/${OutputName}-pdb.zip"

    Log-Group "Building the installer..."
    $Iscc = (Get-Command -Name iscc.exe -ErrorAction SilentlyContinue).Source
    if ( -not $Iscc ) {
        $Iscc = "${env:ProgramFiles(x86)}/Inno Setup 6/ISCC.exe"
    }
    Invoke-External $Iscc /Qp `
        "/DAppVersion=${ProductVersion}" `
        "/DSourceDir=$([IO.Path]::GetFullPath($InstalledRoot))" `
        "/DLicenseFile=$([IO.Path]::GetFullPath("${ProjectRoot}/LICENSE"))" `
        "/O${Release}" `
        "/F${OutputName}-setup" `
        "${ProjectRoot}/packaging/windows/installer.iss"

    Get-ChildItem -Path "${Release}/${OutputName}*" | Format-Table -Property Name, Length | Out-String | Write-Output
    Log-Group
}

Package

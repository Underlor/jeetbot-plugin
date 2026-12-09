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

# Three files for users from one build, all with the same DLL and no debug symbols:
#   <name>-<version>-windows-x64.zip            installed OBS: the folder <name> goes to %ProgramData%\obs-studio\plugins
#   <name>-<version>-windows-x64-portable.zip   portable OBS: unpacked into the OBS folder
#   <name>-<version>-windows-x64-setup.exe      installed OBS: writes the same folder as the first zip
# and <name>-<version>-windows-x64-pdb.zip with <name>.pdb, the symbols of that DLL, for reading crash reports.
# Where each OBS version looks:
#   OBS 33, installed: plugins\<name>\<name>.dll. It also reads plugins\<name>\bin\64bit, but lists a plugin found
#     there as "Legacy" and skips that copy when the first one is loaded.
#   OBS 31.1 and 32, installed: plugins\<name>\bin\64bit\<name>.dll only.
#   OBS 33, portable: <OBS>\plugins\<name>\<name>.dll; <OBS>\obs-plugins\64bit as "Legacy", skipped the same way.
#   OBS 31.1 and 32, portable: <OBS>\obs-plugins\64bit\<name>.dll with <OBS>\data\obs-plugins\<name> only.
# So each package carries both places, and every version loads exactly one copy.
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
    $Installed = "${Release}/${Configuration}/${ProductName}"
    $Stage = [IO.Path]::GetFullPath("${Release}/stage")

    $Dll = "${Installed}/bin/64bit/${ProductName}.dll"
    $Pdb = "${Installed}/bin/64bit/${ProductName}.pdb"
    foreach ( $File in $Dll, $Pdb ) {
        if ( -not ( Test-Path -PathType Leaf -Path $File ) ) {
            throw "${File} is missing"
        }
    }

    Remove-Item -Recurse -Force -ErrorAction SilentlyContinue -Path @(
        $Stage
        "${Release}/${ProductName}-*-windows-*"
    )

    Log-Group "Staging ${ProductName} for installed OBS..."
    $InstalledRoot = "${Stage}/installed"
    $Plugin = "${InstalledRoot}/${ProductName}"
    New-Item -ItemType Directory -Force -Path "${Plugin}/bin/64bit" | Out-Null
    Copy-Item -Path $Dll -Destination $Plugin
    Copy-Item -Path $Dll -Destination "${Plugin}/bin/64bit"
    Copy-Item -Recurse -Path "${Installed}/data" -Destination $Plugin

    Log-Group "Staging ${ProductName} for portable OBS..."
    $PortableRoot = "${Stage}/portable"
    New-Item -ItemType Directory -Force -Path @(
        "${PortableRoot}/plugins/${ProductName}"
        "${PortableRoot}/obs-plugins/64bit"
        "${PortableRoot}/data/obs-plugins"
    ) | Out-Null
    Copy-Item -Path $Dll -Destination "${PortableRoot}/plugins/${ProductName}"
    Copy-Item -Recurse -Path "${Installed}/data" -Destination "${PortableRoot}/plugins/${ProductName}"
    Copy-Item -Path $Dll -Destination "${PortableRoot}/obs-plugins/64bit"
    Copy-Item -Recurse -Path "${Installed}/data" -Destination "${PortableRoot}/data/obs-plugins/${ProductName}"

    foreach ( $Root in $InstalledRoot, $PortableRoot ) {
        Copy-Item -Path "${ProjectRoot}/packaging/windows/README-install.txt" -Destination $Root
        Copy-Item -Path "${ProjectRoot}/LICENSE" -Destination "${Root}/LICENSE.txt"
    }

    Log-Group "Archiving ${ProductName}..."
    Compress-Archive -Force -CompressionLevel Optimal -Path "${InstalledRoot}/*" -DestinationPath "${Release}/${OutputName}.zip"
    Compress-Archive -Force -CompressionLevel Optimal -Path "${PortableRoot}/*" -DestinationPath "${Release}/${OutputName}-portable.zip"
    Compress-Archive -Force -CompressionLevel Optimal -Path $Pdb -DestinationPath "${Release}/${OutputName}-pdb.zip"

    Log-Group "Building the installer..."
    $Iscc = (Get-Command -Name iscc.exe -ErrorAction SilentlyContinue).Source
    if ( -not $Iscc ) {
        $Iscc = "${env:ProgramFiles(x86)}/Inno Setup 6/ISCC.exe"
    }
    Invoke-External $Iscc /Qp `
        "/DAppVersion=${ProductVersion}" `
        "/DSourceDir=$([IO.Path]::GetFullPath($Plugin))" `
        "/DLicenseFile=$([IO.Path]::GetFullPath("${ProjectRoot}/LICENSE"))" `
        "/O${Release}" `
        "/F${OutputName}-setup" `
        "${ProjectRoot}/packaging/windows/installer.iss"

    Get-ChildItem -Path "${Release}/${OutputName}*" | Format-Table -Property Name, Length | Out-String | Write-Output
    Log-Group
}

Package

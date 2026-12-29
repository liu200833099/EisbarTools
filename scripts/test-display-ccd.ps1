param([switch]$ValidateLocalSnapshots)
$ErrorActionPreference = 'Stop'
Push-Location (Join-Path $PSScriptRoot '..')
try {
    if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) {
        $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
        $vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        & "$vs\Common7\Tools\Launch-VsDevShell.ps1" -Arch amd64 -HostArch amd64 -SkipAutomaticLocation | Out-Null
    }
    New-Item -ItemType Directory -Path build-ccd-tests -Force | Out-Null
    cl.exe /nologo /std:c++17 /EHsc /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /Isrc/omni /Fobuild-ccd-tests\ /Febuild-ccd-tests\ccd.exe tests/integration/display_ccd_regression.cpp src/omni/DisplayCcdEngine.cpp src/omni/SystemAutoScheduler.cpp src/omni/WifiFailoverEngine.cpp user32.lib
    if ($LASTEXITCODE) { throw "CCD compilation failed ($LASTEXITCODE)" }
    $snapshots = @()
    if ($ValidateLocalSnapshots) {
        $snapshots = @('morning', 'night') | ForEach-Object { "$env:LOCALAPPDATA\EisbarTools\snapshots\$_.dsc" }
    }
    & .\build-ccd-tests\ccd.exe @snapshots
    if ($LASTEXITCODE) { throw "CCD regression failed ($LASTEXITCODE)" }
} finally {
    Pop-Location
}

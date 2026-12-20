$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot
Set-Location $PSScriptRoot

if (-not (Test-Path "$PSScriptRoot\payload\manifest.json")) {
    throw "installer\payload\manifest.json missing - run python scripts\build_all.py first"
}

$Venv = "$Root\build\installer-venv"
if (-not (Test-Path "$Venv\Scripts\pyinstaller.exe")) {
    python -m venv $Venv
    & "$Venv\Scripts\pip.exe" install --upgrade pip
    & "$Venv\Scripts\pip.exe" install -r "$PSScriptRoot\requirements.txt" pyinstaller
}

& "$Venv\Scripts\pyinstaller.exe" --onefile --windowed --clean `
    --name NBT-DriveStats-Installer `
    --add-data "payload;payload" `
    nbt_drivestats_installer.py

Get-Item "$PSScriptRoot\dist\NBT-DriveStats-Installer.exe" | Select-Object Name, Length

# The server software as a native Linux program (Shipping, Linux x64, cross-compiled with Epic's toolchain
# v26_clang-20.1.8-rockylinux8, LINUX_MULTIARCH_ROOT). Runs headless like the Windows server: -qlserver -nullrhi.
# Output: <Out>\ARENA_Server_Linux\ARENA_Server  (zipped by Tools\MakeDistZips.py as ARENA_Server_Linux.zip; start: run.sh).
# No Quake Live files inside (same checks as Tools\Package.ps1).
#   & Tools\PackageLinuxServer.ps1             (log: Saved\Logs\PackageLinux.log)
#   & Tools\PackageLinuxServer.ps1 -SkipBuild  (only the folder again from the last staged build)
# -Config Development (default): the server writes its log and every error to stdout (systemd journal); Shipping has
# no log at all, so a crash at the start could not be told apart.
param([string]$Out = (Join-Path $PSScriptRoot "..\..\ARENA_Release"), [string]$Engine = $env:UE_ROOT, [switch]$SkipBuild, [string]$Config = "Development")

if (-not $Engine -or -not (Test-Path $Engine)) { Write-Output "!! set -Engine <UE 5.8 folder> or UE_ROOT"; exit 6 }
$Uat = Join-Path $Engine "Engine\Build\BatchFiles\RunUAT.bat"
$Project = Join-Path $PSScriptRoot "..\bfa2.uproject" | Resolve-Path
$Log = Join-Path $PSScriptRoot "..\Saved\Logs\PackageLinux.log"
$Stage = Join-Path $Out "LinuxStage"
if (-not $env:LINUX_MULTIARCH_ROOT) {
    $env:LINUX_MULTIARCH_ROOT = [Environment]::GetEnvironmentVariable("LINUX_MULTIARCH_ROOT", "User")
    if (-not $env:LINUX_MULTIARCH_ROOT) { $env:LINUX_MULTIARCH_ROOT = [Environment]::GetEnvironmentVariable("LINUX_MULTIARCH_ROOT", "Machine") }
}
if (-not $env:LINUX_MULTIARCH_ROOT -or -not (Test-Path $env:LINUX_MULTIARCH_ROOT)) { Write-Output "!! LINUX_MULTIARCH_ROOT not set: install Epic's Linux toolchain first"; exit 5 }
Write-Output ("toolchain: " + $env:LINUX_MULTIARCH_ROOT)

if (-not $SkipBuild) {
    if (Test-Path $Stage) { Remove-Item -Recurse -Force $Stage }
    & $Uat BuildCookRun "-project=$Project" -noP4 -platform=Linux "-clientconfig=$Config" -build -cook -stage -pak -nodebuginfo -archive "-archivedirectory=$Stage" -utf8output -unattended "-ubtargs=-MaxParallelActions=4" *> $Log
    $Code = $LASTEXITCODE
    Write-Output ("BuildCookRun exit code " + $Code)
    if ($Code -ne 0) {
        Select-String -Path $Log -Pattern "error|Error:" | Select-Object -Last 25 | ForEach-Object { "  " + $_.Line }
        exit $Code
    }
}
# the staged build is complete (Engine, bfa2, bfa2.sh): take it from there
$Built = (Resolve-Path (Join-Path $PSScriptRoot "..\Saved\StagedBuilds\Linux")).Path
$Program = if ($Config -eq "Shipping") { "bfa2-Linux-Shipping" } else { "bfa2" }
if (-not (Test-Path (Join-Path $Built "bfa2\Binaries\Linux\$Program"))) { Write-Output "!! no staged Linux build ($Program) in $Built"; exit 3 }
# a staged build of the other configuration may still lie next to it: only this one's program goes along
Get-ChildItem (Join-Path $Built "bfa2\Binaries\Linux") -File | Where-Object { $_.Name -ne $Program -and $_.Name -notlike "*.so*" } | Remove-Item -Force
$Bad = Get-ChildItem $Built -Recurse -File -Include *.pk3, *.bsp, *.md3, *.tga, *.ogg, *.wav, *.shader, *.pdb, *.debug, *.sym | ForEach-Object { $_.FullName }
if ($Bad.Count -gt 0) { Write-Output "!! id / Quake / debug files in the build:"; $Bad | Select-Object -First 20; exit 2 }

$Final = Join-Path $Out "ARENA_Server_Linux"
$Server = Join-Path $Final "ARENA_Server"
# the admin's files in the old baseq3 stay (like Package.ps1 does for the players)
$Keep = Join-Path $Out "LinuxKeep"
if (Test-Path (Join-Path $Server "baseq3")) { if (Test-Path $Keep) { Remove-Item -Recurse -Force $Keep }; Move-Item (Join-Path $Server "baseq3") $Keep }
if (Test-Path $Final) { Remove-Item -Recurse -Force $Final }
New-Item -ItemType Directory -Force $Final | Out-Null
Copy-Item $Built $Server -Recurse -Force
if (Test-Path $Stage) { Remove-Item -Recurse -Force $Stage }
$Base = Join-Path $Server "baseq3"
if (Test-Path $Keep) { Move-Item $Keep $Base } else { New-Item -ItemType Directory -Force $Base | Out-Null }
New-Item -ItemType Directory -Force (Join-Path $Base "scripts"), (Join-Path $Base "maps") | Out-Null
Copy-Item (Join-Path $PSScriptRoot "..\Factories\*.factories") (Join-Path $Base "scripts") -Force
Copy-Item (Join-Path $Out "ARENA_Server\baseq3\server.cfg") (Join-Path $Base "server.cfg") -ErrorAction SilentlyContinue
Copy-Item (Join-Path $Out "ARENA_Server\README_SERVER.txt") (Join-Path $Server "README_SERVER.txt") -ErrorAction SilentlyContinue
# the start script (LF line ends)
$Run = "#!/usr/bin/env bash`n# ARENA server (Linux). Settings: baseq3/server.cfg. Ports: UDP + TCP 7777 (or -port=N).`n# ./run.sh [-map=campgrounds] [-factory=pqlvamp] [-port=7777]`ncd `"`$(dirname `"`$0`")`"`nchmod +x bfa2/Binaries/Linux/$Program 2>/dev/null`nexec ./bfa2/Binaries/Linux/$Program bfa2 -qlserver -nullrhi -nosound -unattended -nosplash -port=7777 `"`$@`"`n"
[System.IO.File]::WriteAllText((Join-Path $Server "run.sh"), $Run, (New-Object System.Text.UTF8Encoding $false))
$Size = (Get-ChildItem $Server -Recurse -File | Measure-Object -Property Length -Sum).Sum / 1MB
Write-Output ("Linux server OK: {0} ({1:N0} MB)" -f $Server, $Size)
Get-ChildItem $Server | ForEach-Object { "  " + $_.Name }

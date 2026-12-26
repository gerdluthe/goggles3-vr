param([switch]$Remove)
$ErrorActionPreference = 'Stop'
$target = Join-Path $env:LOCALAPPDATA 'Goggles3VR'
$driver = Join-Path $target 'goggles3'
function Stopp($t) { Write-Host ''; Write-Host $t -ForegroundColor Red; exit 1 }

if (Get-Process -Name vrserver, vrmonitor -ErrorAction SilentlyContinue) { Stopp 'SteamVR läuft noch. Bitte erst HELI-X und SteamVR beenden und dann neu starten.' }

# SteamVR schreibt seinen Ort in diese Datei, egal in welcher Steam-Bibliothek es liegt
$paths = Join-Path $env:LOCALAPPDATA 'openvr\openvrpaths.vrpath'
if (-not (Test-Path $paths)) { Stopp 'SteamVR wurde nicht gefunden. Bitte SteamVR über Steam installieren, einmal starten und diese Datei erneut ausführen.' }
$reg = $null
foreach ($r in @((Get-Content -Raw -Encoding UTF8 $paths | ConvertFrom-Json).runtime)) {
    $p = Join-Path $r 'bin\win64\vrpathreg.exe'
    if (Test-Path $p) { $reg = $p; break }
}
if (-not $reg) { Stopp 'SteamVR ist eingetragen, aber vrpathreg.exe fehlt. Bitte SteamVR in Steam auf Fehler überprüfen lassen.' }

if ($Remove) {
    & $reg removedriver $driver | Out-Null
    if (Test-Path $target) { Remove-Item -Recurse -Force $target }
    Write-Host 'Der Goggles-3-Treiber ist entfernt.' -ForegroundColor Green
    exit 0
}

$source = Join-Path $PSScriptRoot 'goggles3'
if (-not (Test-Path (Join-Path $source 'bin\win64\driver_goggles3.dll'))) { Stopp 'Dateien fehlen. Bitte die ZIP-Datei zuerst vollständig entpacken.' }
if (Test-Path $driver) { Remove-Item -Recurse -Force $driver }
New-Item -ItemType Directory -Force $target | Out-Null
Copy-Item -Recurse $source $driver
Get-ChildItem -Recurse -File $driver | Unblock-File
& $reg adddriver $driver | Out-Null
$known = @((Get-Content -Raw -Encoding UTF8 $paths | ConvertFrom-Json).external_drivers)
if ($known -notcontains $driver) { Stopp "SteamVR hat den Treiber nicht übernommen: $driver" }
Write-Host 'Fertig. Der Goggles-3-Treiber ist bei SteamVR angemeldet.' -ForegroundColor Green
Write-Host 'Jetzt die Brille einschalten, per USB-C anschließen und HELI-X_VR starten.'
